"""Phase Plant's 256 x 2048 mono wavetable. A self-contained 24 bit FLAC writer.

Fixed 4096-sample blocks, stream-info only, verbatim subframes (RFC 9639).
No global codec install, subprocess, network, plugin library writes or temp PCM.
"""

from hashlib import md5
from pathlib import Path
from .synth_codec import sha
from .synth_wave import read


def crc_table(width, poly):
    table = []
    mask = (1 << width) - 1
    top = 1 << (width - 1)
    for i in range(256):
        x = i << (width - 8)
        for _ in range(8):
            x = ((x << 1) ^ (poly if x & top else 0)) & mask
        table.append(x)
    return table


_CRC8 = crc_table(8, 0x07)
_CRC16 = crc_table(16, 0x8005)


def flac(data):
    """Encode exactly one complete PP table. Return quantization/clipping evidence."""
    if len(data) != 256 * 2048:
        raise ValueError("Expect 256 frames of 2048 samples")
    digest = md5(usedforsecurity=False)
    stream = bytearray()
    clipped = 0
    for index in range(128):
        # 4096 per frame, 44100 Hz, mono 24-bit, single-octet frame numbers 0..127.
        h = bytes([255, 248, 201, 12, index])
        c = 0
        for byte in h:
            c = _CRC8[c ^ byte]
        block = bytearray(h + bytes([c, 2]))
        little = bytearray()
        for n in data[index * 4096 : (index + 1) * 4096]:
            v = round(n * 8388608)
            if abs(n) > 1:
                clipped += 1
            v = min(8388607, max(-8388608, v))
            sample = v.to_bytes(3, "big", signed=True)
            block.extend(sample)
            little.extend(sample[::-1])
        digest.update(little)
        c = 0
        for byte in block:
            c = (c << 8 & 65535) ^ _CRC16[(c >> 8) ^ byte]
        stream.extend(block)
        stream.extend(c.to_bytes(2, "big"))
    size = (len(stream) // 128).to_bytes(3, "big")
    flags = ((44100 << 44) | (23 << 36) | len(data)).to_bytes(8, "big")
    head = b"fLaC\x80\x00\x00\x22\x10\x00\x10\x00" + size + size + flags + digest.digest()
    return head + stream, dict(clipped_samples=clipped, pcm_md5=digest.hexdigest(), pcm_bits=24)


def expand(samples, mode):
    if mode not in ("linear", "nearest"):
        raise ValueError("Use linear or nearest interpolation between frames")
    if len(samples) == 256 * 2048:
        return samples
    last = len(samples) // 2048 - 1
    out = []
    for i in range(256):
        ix, frac = divmod(i * last, 255)
        a = ix * 2048
        if mode == "nearest" or not frac:
            a += 2048 * int(frac > 127)
            out.extend(samples[a : a + 2048])
        else:
            d = frac / 255
            out.extend(
                x * (1 - d) + y * d for x, y in zip(samples[a : a + 2048], samples[a + 2048 : a + 4096])
            )
    return out


def references(node):
    if isinstance(node, dict):
        if node.get("$type") == "resource_reference" and isinstance(node.get("path"), str):
            yield node["path"]
        for v in node.values():
            yield from references(v)
    elif isinstance(node, list):
        for v in node:
            yield from references(v)


def index(e):
    k = e.get("index")
    if type(k) is not int or k < 0:
        raise ValueError("Use the generator array index, from state.generators")
    return k


def bind(o, e):
    i = index(e)
    node = o["model"]["voice"]["modules"][i]
    if node["type"] != "wavetable_generator":
        raise ValueError("Choose an existing wavetable_generator by array index")
    data, info = read(e["path"], e.get("frame_samples", 2048), e.get("channel", "mix"))
    mode = e.get("interpolation", "linear")
    converted, proof = flac(expand(data, mode))
    digest = sha(converted)
    asset = "wt-" + digest[:24] + ".flac"
    known = o["_resources"]
    if asset in known and known[asset] != digest:
        raise ValueError("Another embedded table already owns this resource path")
    name = e.get("name") or Path(e["path"]).stem
    if not isinstance(name, str):
        raise ValueError("Use a text wavetable name")
    group = node["wavetable"]
    slot = group["wavetable"]
    prior = set(references(slot))
    group["wavetable_name"] = name
    slot["data"] = {
        "$type": "wavetable_reference",
        "edited": "true",
        "path": ["user", asset],
        "resource": {"$type": "resource_reference", "path": asset},
    }
    known[asset] = digest
    added = o.setdefault("_new_assets", {})
    added[asset] = converted
    orphan = prior - set(references(o["model"]))
    for key in orphan:
        known.pop(key, None)
        added.pop(key, None)
    if "frame" in e and "position" in e:
        raise ValueError("Use frame 1..256 or position 0..1")
    if "frame" in e:
        n = e["frame"]
        if type(n) is not int or not 1 <= n <= 256:
            raise ValueError("Phase Plant table frame 1..256")
        group["frame"] = str(n - 1)
    if "position" in e:
        u = float(e["position"])
        if not 0 <= u <= 1:
            raise ValueError("Use position 0..1")
        group["frame"] = str(round(255 * u))
    return dict(
        **info,
        **proof,
        generator=i,
        resource=asset,
        name=name,
        resource_sha256=digest,
        table_frames=256,
        interpolation=mode,
        retired_resources=sorted(orphan),
    )


def describe(o):
    for i, gen in enumerate(o["model"]["voice"]["modules"]):
        if gen["type"] != "wavetable_generator":
            continue
        w = gen["wavetable"]
        q = w.get("wavetable", {}).get("data", {})
        path = q.get("resource", {}).get("path")
        data = o.get("_resources", {}).get(path)
        yield dict(
            array_index=i,
            name=w["wavetable_name"],
            frame=float(w["frame"]) + 1,
            embedded=data is not None,
            resource=path,
            resource_sha256=data,
            path=q.get("path"),
        )
