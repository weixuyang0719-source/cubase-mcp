"""Advertise a lean JSON Schema without changing what the server accepts.

Pydantic still validates every call against the full argument model, so everything below only changes what
tools/list shows (the model-facing cost). Each rewrite is behaviour-neutral:

* Positions: every position also parses from a string ('5:1', '5:1:240', 'tick:960', '12.5s' where seconds are
  allowed), and 602/602 positions in the blind logs were strings, so the Position/ProjectTick/ProjectSeconds
  object branches (and their $defs, repeated in 21 tools) are advertised as one string. Dicts are still accepted.
* Optional parameters: the `{"type": "null"}` branch and `"default": null` are dropped; omitting the argument is
  the same call and an explicit null is still accepted.
* `integer | number` is advertised as `number`; pydantic-only keywords (gt/ge/lt/le) become JSON Schema keywords.
* `$defs` used once are inlined, unused ones dropped; `additionalProperties: false` stays on the root only
  (nested models still forbid unknown keys and say so in the error).
"""

from __future__ import annotations

import copy
import json
from typing import Any

_POSITION_DEFS = {"Position", "ProjectTick", "ProjectSeconds"}
_PYDANTIC_BOUNDS = {"gt": "exclusiveMinimum", "ge": "minimum", "lt": "exclusiveMaximum", "le": "maximum"}
MUSICAL_HINT = "bar.beat.16th.tick '5.2.3.0' / '5:1'"
SECONDS_HINT = "bar.beat.16th.tick '5.2.3.0' / '12.5s'"


def _ref_name(node: Any) -> str | None:
    if isinstance(node, dict) and isinstance(node.get("$ref"), str) and node["$ref"].startswith("#/$defs/"):
        return node["$ref"][len("#/$defs/"):]
    return None


def _is_null(node: Any) -> bool:
    return node == {"type": "null"}


def _position_kind(branches: list[Any]) -> str | None:
    """Automation also accepts numeric seconds, unlike other position fields."""
    refs = {_ref_name(b) for b in branches} - {None}
    rest = [b for b in branches if _ref_name(b) is None and not _is_null(b)]
    if (refs == _POSITION_DEFS and len(rest) == 2 and {"type": "string"} in rest
            and {"type": "number", "minimum": 0} in rest):
        return "automation"
    if not refs or not refs <= _POSITION_DEFS or rest != [{"type": "string"}]:
        return None
    return "seconds" if "ProjectSeconds" in refs else "musical"


def _with_hint(description: str | None, kind: str) -> str:
    hint = SECONDS_HINT if kind == "seconds" else MUSICAL_HINT
    if not description:
        return f"{hint}."
    if "'" in description:  # already shows the string form
        return description
    return f"{description.rstrip('.')}: {hint}."


def _simplify(node: Any) -> Any:
    if isinstance(node, list):
        return [_simplify(n) for n in node]
    if not isinstance(node, dict):
        return node
    node = {k: _simplify(v) for k, v in node.items()}
    for src, dst in _PYDANTIC_BOUNDS.items():
        if src in node and dst not in node and ("anyOf" in node or "type" in node):
            node[dst] = node.pop(src)
    branches = node.get("anyOf")
    if not isinstance(branches, list):
        return node
    kind = _position_kind(branches)
    if kind is not None:
        out = {k: v for k, v in node.items() if k not in ("anyOf", "default", "description")}
        if kind == "automation":
            out["anyOf"] = [{"type": "string"}, {"type": "number", "minimum": 0}]
            out["description"] = "Seconds or '12.5s', 'tick:960', '5.2.3.0'."
            return out
        out["type"] = "string"
        if node.get("default") is not None:
            out["default"] = node["default"]
        out["description"] = _with_hint(node.get("description"), kind)
        return out
    non_null = [b for b in branches if not _is_null(b)]
    if len(non_null) == 2 and {"type": "integer"} in non_null and {"type": "number"} in non_null:
        non_null = [{"type": "number"}]
    if len(non_null) == len(branches) and non_null == branches:
        return node
    out = {k: v for k, v in node.items() if k != "anyOf"}
    if out.get("default", 0) is None:
        del out["default"]
    if len(non_null) == 1:
        inner = non_null[0]
        if isinstance(inner, dict) and not (set(inner) & set(out)):
            merged = {**inner, **out}
            # bounds written on the union (pydantic `gt` on `Tick | None`) apply to the single branch
            return merged
        out["anyOf"] = non_null  # keep structure when keys would collide
        return out
    out["anyOf"] = non_null
    return out


def _count_refs(node: Any, counts: dict[str, int]) -> None:
    if isinstance(node, dict):
        name = _ref_name(node)
        if name:
            counts[name] = counts.get(name, 0) + 1
        for v in node.values():
            _count_refs(v, counts)
    elif isinstance(node, list):
        for v in node:
            _count_refs(v, counts)


def _inline(node: Any, defs: dict[str, Any], single: set[str]) -> Any:
    if isinstance(node, list):
        return [_inline(n, defs, single) for n in node]
    if not isinstance(node, dict):
        return node
    name = _ref_name(node)
    if name in single:
        target = _inline(copy.deepcopy(defs[name]), defs, single)
        extra = {k: v for k, v in node.items() if k != "$ref"}
        return {**target, **extra}
    return {k: _inline(v, defs, single) for k, v in node.items()}


def _strip_nested_closed(node: Any, root: bool) -> Any:
    if isinstance(node, list):
        return [_strip_nested_closed(n, False) for n in node]
    if not isinstance(node, dict):
        return node
    out = {}
    for k, v in node.items():
        if k == "additionalProperties" and v is False and not root:
            continue
        out[k] = _strip_nested_closed(v, False) if k != "$defs" else {
            dk: _strip_nested_closed(dv, False) for dk, dv in v.items()
        }
    return out


def lean_input_schema(schema: dict[str, Any]) -> dict[str, Any]:
    schema = _simplify(copy.deepcopy(schema))
    defs = schema.pop("$defs", None) or {}
    for _ in range(4):  # defs can reference defs
        counts: dict[str, int] = {}
        _count_refs(schema, counts)
        for d in defs.values():
            _count_refs(d, counts)
        defs = {k: v for k, v in defs.items() if counts.get(k)}
        single = {k for k, n in counts.items() if n == 1 and k in defs}
        if not single:
            break
        schema = _inline(schema, defs, single)
        defs = {k: _inline(v, defs, single) for k, v in defs.items() if k not in single}
    if defs:
        schema["$defs"] = defs
    return _strip_nested_closed(schema, True)


def is_trivial_output_schema(schema: Any) -> bool:
    """`{"type": "object", "additionalProperties": true}` says nothing a client can use."""
    return isinstance(schema, dict) and {k: v for k, v in schema.items() if k != "additionalProperties"} == {
        "type": "object"
    } and schema.get("additionalProperties", True) is True


def size(obj: Any) -> int:
    return len(json.dumps(obj).encode("utf-8"))
