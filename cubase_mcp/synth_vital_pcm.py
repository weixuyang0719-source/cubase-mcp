"""Keep Vital 1.5.5 sample serialization from slipping on repeated preset edits.

The plug-in saves length frames at the start of its backing buffer. On this
version that includes four padding frames and omits the last four frames.
Never infer that an arbitrary input file has padding. Never change a capture,
even when a load-ready version of its PCM is available.
"""

import array
import base64
from functools import lru_cache
import json
from pathlib import Path
import struct
from .synth_codec import VITAL, compact, decode, fresh, sha
from .synth_vital_motion import sample_info

KEYS = ("samples", "samples_stereo")
PREFIX = b"\0" * 8
_FLOAT = struct.Struct("<f")


def _f(v):
    return _FLOAT.unpack(_FLOAT.pack(v))[0]


@lru_cache(maxsize=1)
def _pcm_map():
    # Exhaustively checked with the installed VST's signed PCM16 serializer.
    factor = _f(1 / 32767.0)
    return tuple(max(-32767, int(_f(_f(i * factor) * 32767))) for i in range(-32768, 32768))


def serialized(original):
    src = array.array("h", original)
    if src.itemsize != 2:
        raise ValueError("PCM16 requires 16-bit shorts")
    lut = _pcm_map()
    x = array.array("h", (lut[v + 32768] for v in src[:-4]))
    return PREFIX[: len(original)] + x.tobytes()


def _pcm(v):
    return base64.b64decode(v, validate=True)


def prove(sample, got):
    if (
        not sample
        or not got
        or "samples" not in sample
        or {k for k in KEYS if k in sample} != {k for k in KEYS if k in got}
        or any(sample.get(k) != got.get(k) for k in ("name", "length", "sample_rate"))
    ):
        return None
    rows = []
    for key in KEYS:
        if key not in sample:
            continue
        x, y = map(_pcm, (sample[key], got[key]))
        if len(x) != 2 * sample["length"] or serialized(x) != y:
            return None
        rows.append(dict(input_sha256=sha(x), read_sha256=sha(y), compared_samples=max(0, len(x) // 2 - 4)))
    return dict(
        rule="vital_1.5.5_float32_pcm16_and_leading_padding",
        channels=rows,
        file_padding_frames=min(4, sample["length"]),
        tail_observed=False,
        scope="Every returned PCM16 word matched. The plug-in does not return the final four frames.",
    )


def _store():
    from .core.sound_library import snapshot_dir

    return Path(snapshot_dir()) / "VitalSampleProof"


def _persist(path, payload):
    try:
        fresh(path, payload)
    except FileExistsError:
        if path.read_bytes() != payload:
            raise ValueError("Unexpected Vital sample evidence at " + str(path))


def _owner(binding, current):
    return sha(compact([binding["project_id"], binding["plugin_id"], sample_info(current)]))


def _read(path):
    return json.loads(path.read_bytes())


def _marker(path, raw):
    return _store() / ("capture-" + sha(compact([str(Path(path).resolve()).casefold(), sha(raw)])) + ".json")


def _supported(binding, version, obj):
    return (
        binding.get("class_id") == VITAL
        and version == "1.5.5"
        and obj.get("synth_version") == "1.5.5"
        and obj.get("settings", {}).get("sample", {}).get("samples")
    )


def _memory(binding, settings):
    p = _store() / ("match-" + _owner(binding, settings) + ".json")
    if p.is_file() and not p.with_suffix(".ambiguous").exists():
        try:
            original = _read(p)
            if prove(original, settings["sample"]):
                return original
        except (OSError, TypeError, ValueError, KeyError):
            pass
    return None


def _repair(current, known):
    out = dict(current)
    if known and prove(known, current):
        out.update({k: known[k] for k in KEYS if k in known})
        return out, dict(origin="last_submitted_input", tail="from_input_not_observable", frame_offset=4)
    for key in KEYS:
        if key not in current:
            continue
        data = _pcm(current[key])
        if len(data) != current["length"] * 2 or not data.startswith(PREFIX):
            return current, dict(origin="unknown", tail="unchanged", frame_offset=0)
        out[key] = base64.b64encode(data[8:] + PREFIX).decode("ascii")
    if not prove(out, current):
        return current, dict(origin="unrecognized", tail="unchanged", frame_offset=0)
    return out, dict(origin="captured_pcm", tail="zero_filled_last_four_unobservable_frames", frame_offset=4)


def capture(rec, binding, version, submitted=None):
    if binding.get("class_id") != VITAL or version != "1.5.5":
        return rec
    try:
        path = Path(rec["path"])
        raw = path.read_bytes()
        _, obj, _ = decode(raw)
        if not _supported(binding, version, obj):
            return rec
        s = obj["settings"]
        current = s["sample"]
        original = None
        if submitted is not None:
            candidate = decode(submitted)[1]["settings"].get("sample")
            if prove(candidate, current):
                original = candidate
                pointer = _store() / ("match-" + _owner(binding, s) + ".json")
                if not pointer.exists():
                    _persist(pointer, compact(candidate))
                elif _read(pointer) != candidate:
                    # Tails can collide. The capture stays independent and uses
                    # the input from this request. Do not trust an older tail.
                    _persist(pointer.with_suffix(".ambiguous"), b"multiple")
        if original is None:
            original = _memory(binding, s)
        repaired, note = _repair(current, original)
        marker = {"evidence": note}
        if note["origin"] == "last_submitted_input":
            blob = compact(repaired)
            key = sha(blob)
            _persist(_store() / (key + ".pcm.json"), blob)
            marker["input"] = key
        _persist(_marker(path, raw), compact(marker))
        rec["vital_sample"] = note
    except (KeyError, TypeError, ValueError, OSError) as ex:
        rec["sample_warning"] = "Raw snapshot saved. No sample provenance: " + str(ex)
    return rec


def prepare(obj, raw, source=None, binding=None, version=None):
    """Return a new sample dictionary. Never modify the owned precondition."""
    if obj.get("synth_version") != "1.5.5" or not obj.get("settings", {}).get("sample", {}).get("samples"):
        return None
    current = obj["settings"]
    if source is None:
        if not binding or not _supported(binding, version, obj):
            return None
        return _repair(current["sample"], _memory(binding, current))
    path = _marker(source, raw)
    if not path.is_file():
        return None
    tag = _read(path)
    key = tag.get("input")
    original = None
    if key:
        if not isinstance(key, str) or len(key) != 64 or not all(c in "0123456789abcdef" for c in key):
            raise ValueError("Invalid Vital sample provenance marker")
        blob = (_store() / (key + ".pcm.json")).read_bytes()
        if sha(blob) != key:
            raise ValueError("Vital sample proof no longer matches its content")
        original = json.loads(blob)
        if not prove(original, current["sample"]):
            raise ValueError("Vital sample no longer matches its capture")
    return _repair(current["sample"], original)
