"""Script mode of cubase_batch (code=...): a short Python-subset program in ONE MCP call; every tool is a function.

Why a hand-rolled interpreter instead of exec(): the program is written by a model (possibly steered by text it read
from a project, a file name or a plug-in name), and the server runs on the owner's own PC. The program is parsed with
`ast` and *walked* here; it is never compiled or exec'd. A script can only reach

  * plain values: None, bool, int, float, str, list, tuple, dict, set (tool results are plain JSON values),
  * the tool functions (each call goes through the same validation, harness guard and dispatch as a direct call),
  * a short list of builtins and `math` functions, and whitelisted methods of the plain value types.

There is no attribute access except those methods (and nothing starting with '_'), no import, no def-with-decorators,
no class, no with/async/yield/global, no eval/exec/open/getattr (type/isinstance only over the plain value types). Budgets (all checked by the walker): tool
calls, wall time, evaluation steps, loop iterations, allocated elements, string/list length, int size, function
depth, and no recursion (a function may not be re-entered while it runs). Operations whose native cost could explode
on adversarial data (==, `in`, sorting, hashing tuples, rendering) first walk their operands with a node budget.

What the model gets back: what the script returns (or its last expression) and prints, plus an always-kept log of
every tool call (tool, line, ok/failed, wrote or read, the status/outcome/warning facts), the full result of every
failed call, and - if the script stopped - where and why, and how many writes ran before the stop (nothing is rolled
back). A failed tool status raises ToolFailed in the script; uncaught, it stops the script (status 'incomplete').
"""
from __future__ import annotations

import ast
import json
import math
import time
from collections.abc import Awaitable, Callable
from dataclasses import dataclass, field
from functools import cmp_to_key
from typing import Any

from .aci_errors import Receipt, receipt
from .batch import ALWAYS_KEEP, NOT_BATCHABLE, dispatch_plan, failure_of, plan_not_submitted, plan_unknown
from .cooperation import paused

NOT_SCRIPTABLE = NOT_BATCHABLE  # same exclusions as batch steps (cubase_batch itself included)
LOG_FACTS = (*ALWAYS_KEEP, "reason", "written")


@dataclass(frozen=True)
class Limits:
    max_calls: int = 2048             # pass 2 (owner): tool calls are not a safety limit; was 256
    max_seconds: float = 1800.0       # pass 2: was 300
    max_steps: int = 2_000_000
    max_iterations: int = 200_000
    max_len: int = 200_000            # one str / list / dict / set / tuple
    max_alloc: int = 5_000_000        # elements + characters created by the script in total
    max_int_bits: int = 4096
    max_func_depth: int = 16
    max_walk: int = 100_000           # nodes walked before ==, in, sort, hash, render
    max_walk_depth: int = 64
    max_code_chars: int = 20_000
    max_ast_depth: int = 40
    max_output_chars: int = 24_000
    max_printed_chars: int = 8_000
    max_failures_kept: int = 4


@dataclass
class Host:
    """What the interpreter may use from the server."""
    names: set[str]                                                   # callable tool names (visible + aliases)
    validate: Callable[[str, dict[str, Any], bool], tuple[str, dict[str, Any]]]
    call: Callable[[str, dict[str, Any]], Awaitable[Any]]
    is_write: Callable[[str], bool]
    guard: Callable[[str, dict[str, Any]], dict[str, Any] | None] | None = None
    progress: Callable[[int, str], Awaitable[None]] | None = None
    hidden: dict[str, str] = field(default_factory=dict)              # name -> why it is not callable here
    # d40 deferred execution: consecutive calls `plannable(real, args)` says can share one set are queued and sent by
    # `plan([(real, args), ...]) -> [(result, failed, ran), ...]` when a result is needed (or before any other call).
    plannable: Callable[[str, dict[str, Any]], bool] | None = None
    plan: Callable[[list[tuple[str, dict[str, Any]]]], Awaitable[list[tuple[Any, str | None, bool]]]] | None = None
    is_write_call: Callable[[str, dict[str, Any]], bool] | None = None


class ScriptInvalid(Exception):
    def __init__(self, problems: list[str]):
        self.problems = problems
        super().__init__("Nothing was run; the script has problems: " + "; ".join(problems))


# --------------------------------------------------------------------------------------------- control flow

class _Abort(BaseException):
    """Budget or harness stop: not catchable by the script."""

    def __init__(self, kind: str, message: str):
        super().__init__(message)
        self.kind, self.message = kind, message


class _Raised(Exception):
    """A script-level exception (catchable with try/except)."""

    def __init__(self, kind: str, info: dict[str, Any]):
        super().__init__(info.get("error", kind))
        self.kind, self.info = kind, {"type": kind, **info}


class _Return(BaseException):
    def __init__(self, value: Any):
        self.value = value


class _Break(BaseException):
    pass


class _Continue(BaseException):
    pass


# --------------------------------------------------------------------------------------------- whitelists

_STMT = (ast.Module, ast.Expr, ast.Assign, ast.AugAssign, ast.If, ast.For, ast.While, ast.Break, ast.Continue,
         ast.Pass, ast.Return, ast.FunctionDef, ast.Try, ast.Raise, ast.Assert, ast.Delete, ast.ExceptHandler)
_EXPR = (ast.Constant, ast.Name, ast.BinOp, ast.UnaryOp, ast.BoolOp, ast.Compare, ast.IfExp, ast.Call, ast.Attribute,
         ast.Subscript, ast.Slice, ast.List, ast.Tuple, ast.Dict, ast.Set, ast.ListComp, ast.SetComp, ast.DictComp,
         ast.GeneratorExp, ast.JoinedStr, ast.FormattedValue, ast.Lambda, ast.Starred, ast.NamedExpr, ast.keyword,
         ast.arguments, ast.arg, ast.comprehension)
_OPS = (ast.Load, ast.Store, ast.Del, ast.Add, ast.Sub, ast.Mult, ast.Div, ast.FloorDiv, ast.Mod, ast.Pow,
        ast.BitAnd, ast.BitOr, ast.BitXor, ast.LShift, ast.RShift, ast.USub, ast.UAdd, ast.Not, ast.Invert, ast.And,
        ast.Or, ast.Eq, ast.NotEq, ast.Lt, ast.LtE, ast.Gt, ast.GtE, ast.In, ast.NotIn, ast.Is, ast.IsNot)
_ALLOWED = _STMT + _EXPR + _OPS
_CONST_TYPES = (type(None), bool, int, float, str)

CATCHABLE = {"Exception", "ToolFailed", "KeyError", "IndexError", "ValueError", "TypeError", "ZeroDivisionError",
             "AssertionError", "RuntimeError", "ArithmeticError", "LookupError", "NameError", "OverflowError"}
RAISABLE = {"Exception", "ValueError", "RuntimeError", "AssertionError", "KeyError", "TypeError"}
_PARENTS = {"KeyError": "LookupError", "IndexError": "LookupError", "ZeroDivisionError": "ArithmeticError",
            "OverflowError": "ArithmeticError"}

_STR_METHODS = {"lower", "upper", "strip", "lstrip", "rstrip", "split", "rsplit", "startswith", "endswith", "replace",
                "find", "rfind", "count", "index", "join", "title", "capitalize", "casefold", "isdigit", "isalpha",
                "isalnum", "isspace", "islower", "isupper", "isnumeric", "splitlines", "partition", "rpartition",
                "removeprefix", "removesuffix"}
_LIST_METHODS = {"append", "extend", "insert", "pop", "remove", "index", "count", "sort", "reverse", "copy", "clear"}
_DICT_METHODS = {"get", "keys", "values", "items", "pop", "setdefault", "update", "copy", "clear"}
_SET_METHODS = {"add", "discard", "remove", "pop", "union", "intersection", "difference", "symmetric_difference",
                "issubset", "issuperset", "isdisjoint", "update", "copy", "clear"}
_TUPLE_METHODS = {"index", "count"}
_MATH = {"floor": math.floor, "ceil": math.ceil, "sqrt": math.sqrt, "log": math.log, "log10": math.log10,
         "log2": math.log2, "exp": math.exp, "sin": math.sin, "cos": math.cos, "tan": math.tan, "atan2": math.atan2,
         "fabs": math.fabs, "hypot": math.hypot, "isclose": math.isclose, "trunc": math.trunc,
         "copysign": math.copysign, "isfinite": math.isfinite, "isnan": math.isnan,
         "pi": math.pi, "e": math.e, "tau": math.tau, "inf": math.inf}
_METHOD_NAMES = _STR_METHODS | _LIST_METHODS | _DICT_METHODS | _SET_METHODS | _TUPLE_METHODS | set(_MATH)
BUILTIN_NAMES = {"len", "range", "min", "max", "sum", "sorted", "round", "enumerate", "zip", "abs", "int", "float",
                 "str", "bool", "list", "dict", "tuple", "set", "any", "all", "reversed", "map", "filter", "print",
                 "divmod", "pow", "repr", "chr", "ord", "math", "True", "False", "None", "type", "isinstance"}
# Deploy 31 (blind round): type()/isinstance() over the plain value types only. type(x) answers the builtin that names
# x's type (so `type(x) == dict` / `is dict` work); NoneType is its own marker.
_TYPE_OF = {bool: "bool", int: "int", float: "float", str: "str", list: "list", tuple: "tuple", dict: "dict",
            set: "set", type(None): "NoneType"}
_TYPE_CLASSES = {name: cls for cls, name in _TYPE_OF.items()}

_CONTAINERS = (list, tuple, dict, set)
_VALUE_TYPES = (type(None), bool, int, float, str, list, tuple, dict, set)


class _Func:
    __slots__ = ("node", "env", "name")

    def __init__(self, node: ast.FunctionDef | ast.Lambda, env: "_Env", name: str):
        self.node, self.env, self.name = node, env, name


class _Builtin:
    __slots__ = ("name",)
    _cache: dict[str, "_Builtin"] = {}

    def __new__(cls, name: str):
        # One object per name, so `type(x) is dict` holds like in Python.
        hit = cls._cache.get(name)
        if hit is None:
            hit = cls._cache[name] = super().__new__(cls)
            hit.name = name
        return hit

    def __init__(self, name: str):
        pass


class _Tool:
    __slots__ = ("name",)

    def __init__(self, name: str):
        self.name = name


class _Method:
    __slots__ = ("obj", "name")

    def __init__(self, obj: Any, name: str):
        self.obj, self.name = obj, name


class _Math:
    __slots__ = ()


class _Pending:
    """A deferred tool call's result (d40): resolved when the queue is sent; every read of it forces the send."""
    __slots__ = ("done", "value", "failed")

    def __init__(self) -> None:
        self.done, self.value, self.failed = False, None, None


_MATH_NS = _Math()


class _Env:
    __slots__ = ("vars", "parent")

    def __init__(self, parent: "_Env | None" = None):
        self.vars: dict[str, Any] = {}
        self.parent = parent

    def find(self, name: str) -> "_Env | None":
        env: _Env | None = self
        while env is not None:
            if name in env.vars:
                return env
            env = env.parent
        return None


# --------------------------------------------------------------------------------------------- static check

def check(code: str, host: Host, limits: Limits = Limits()) -> ast.Module:
    """Parse and check the whole script before anything runs. Raises ScriptInvalid."""
    if not isinstance(code, str) or not code.strip():
        raise ScriptInvalid(["code is empty"])
    if len(code) > limits.max_code_chars:
        raise ScriptInvalid([f"code is {len(code)} characters; the limit is {limits.max_code_chars}"])
    try:
        tree = ast.parse(code, mode="exec")
    except SyntaxError as exc:
        raise ScriptInvalid([f"line {exc.lineno}: syntax error: {exc.msg}"]) from None
    except (RecursionError, MemoryError, ValueError) as exc:
        raise ScriptInvalid([f"cannot parse: {type(exc).__name__}"]) from None
    problems: list[str] = []
    assigned: set[str] = set()
    loads: list[tuple[str, int]] = []
    tool_calls: list[ast.Call] = []

    def bad(node: ast.AST, msg: str) -> None:
        if len(problems) < 12:
            problems.append(f"line {getattr(node, 'lineno', '?')}: {msg}")

    def ident(node: ast.AST, name: str | None) -> None:
        if name and name.startswith("__"):
            bad(node, f"names starting with '__' are not allowed ('{name}')")

    def store(target: ast.AST) -> None:
        if isinstance(target, ast.Name):
            assigned.add(target.id)
        elif isinstance(target, (ast.Tuple, ast.List)):
            for elt in target.elts:
                store(elt)

    def walk(node: ast.AST, depth: int) -> None:
        if depth > limits.max_ast_depth:
            bad(node, f"nested deeper than {limits.max_ast_depth} levels")
            return
        if not isinstance(node, _ALLOWED):
            what = type(node).__name__
            hint = {"Import": "imports are not available", "ImportFrom": "imports are not available",
                    "ClassDef": "classes are not available", "With": "'with' is not available",
                    "Global": "'global' is not available", "Nonlocal": "'nonlocal' is not available",
                    "Yield": "generators are not available", "Await": "'await' is not needed: tools are plain calls",
                    "AsyncFunctionDef": "use plain 'def'", "Match": "'match' is not available",
                    "TryStar": "'except*' is not available"}.get(what, f"'{what}' is not available")
            bad(node, hint)
            return
        if isinstance(node, ast.Constant) and not isinstance(node.value, _CONST_TYPES):
            bad(node, f"constant of type {type(node.value).__name__} is not available")
        elif isinstance(node, ast.Name):
            ident(node, node.id)
            if isinstance(node.ctx, ast.Load):
                loads.append((node.id, node.lineno))
            else:
                assigned.add(node.id)
        elif isinstance(node, ast.Attribute):
            if node.attr.startswith("_"):
                bad(node, f"attribute '{node.attr}' is not available")
            elif node.attr not in _METHOD_NAMES:
                bad(node, f"'.{node.attr}' is not available: use x['{node.attr}'] for a result field "
                          "(only str/list/dict/set methods and math.* exist)")
            if not isinstance(node.ctx, ast.Load):
                bad(node, "assigning to attributes is not available; use d['key'] = ...")
        elif isinstance(node, ast.arg):
            ident(node, node.arg)
            assigned.add(node.arg)
            if node.annotation is not None:
                node.annotation = None  # ignored, never evaluated
        elif isinstance(node, ast.keyword):
            ident(node, node.arg)
        elif isinstance(node, ast.FunctionDef):
            ident(node, node.name)
            assigned.add(node.name)
            if node.decorator_list:
                bad(node, "decorators are not available")
            node.returns = None
            if getattr(node, "type_params", None):
                bad(node, "type parameters are not available")
        elif isinstance(node, ast.arguments):
            if node.vararg or node.kwarg or node.kwonlyargs or node.posonlyargs:
                bad(node, "only plain parameters (with defaults) are available")
        elif isinstance(node, ast.ExceptHandler):
            ident(node, node.name)
            if node.name:
                assigned.add(node.name)
            names = ([node.type] if isinstance(node.type, ast.Name) else
                     list(node.type.elts) if isinstance(node.type, ast.Tuple) else [] if node.type is None else None)
            if names is None or any(not isinstance(n, ast.Name) or n.id not in CATCHABLE for n in names):
                bad(node, f"except can catch: {', '.join(sorted(CATCHABLE))}")
            for child in node.body:
                walk(child, depth + 1)
            return
        elif isinstance(node, ast.Raise):
            if node.cause is not None:
                bad(node, "'raise ... from' is not available")
            exc = node.exc
            if exc is not None and not (isinstance(exc, ast.Call) and isinstance(exc.func, ast.Name)
                                        and exc.func.id in RAISABLE and not exc.keywords and len(exc.args) <= 1):
                bad(node, f"raise one of {', '.join(sorted(RAISABLE))} with a message, e.g. raise ValueError('...')")
                return
            if exc is not None:
                for a in exc.args:
                    walk(a, depth + 1)
            return
        elif isinstance(node, ast.Starred) and not isinstance(node.ctx, ast.Load):
            bad(node, "starred assignment is not available")
        elif isinstance(node, (ast.Assign, ast.AugAssign)):
            for t in (node.targets if isinstance(node, ast.Assign) else [node.target]):
                store(t)
        elif isinstance(node, ast.For):
            store(node.target)
        elif isinstance(node, ast.comprehension):
            store(node.target)
            if node.is_async:
                bad(node, "async comprehensions are not available")
        elif isinstance(node, ast.NamedExpr):
            store(node.target)
        elif isinstance(node, ast.JoinedStr):
            pass
        elif isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id in host.names:
            tool_calls.append(node)
        for child in ast.iter_child_nodes(node):
            walk(child, depth + 1)

    walk(tree, 0)
    if problems:
        raise ScriptInvalid(problems[:12])

    def loops(node: ast.AST, in_loop: bool) -> None:
        if isinstance(node, (ast.Break, ast.Continue)) and not in_loop:
            bad(node, f"'{type(node).__name__.lower()}' outside a loop")
        if isinstance(node, (ast.FunctionDef, ast.Lambda)):
            in_loop = False
        if isinstance(node, (ast.For, ast.While)):
            for child in ast.iter_child_nodes(node):
                in_body = any(child is b for b in node.body)
                loops(child, True if in_body else in_loop)
            return
        for child in ast.iter_child_nodes(node):
            loops(child, in_loop)

    loops(tree, False)
    known = assigned | BUILTIN_NAMES | host.names
    seen: set[str] = set()
    for name, line in loads:
        if name in known or name in seen:
            continue
        seen.add(name)
        if name in NOT_SCRIPTABLE:
            problems.append(f"line {line}: '{name}' is not available inside a script (Cubase launch / UI "
                            "fallback tools need their own call); call it on its own")
        elif name in host.hidden:
            problems.append(f"line {line}: '{name}': {host.hidden[name]}")
        elif name in CATCHABLE:
            problems.append(f"line {line}: '{name}' can only be used in except/raise")
        else:
            problems.append(f"line {line}: unknown name '{name}'")
    for call in tool_calls:
        name = call.func.id  # type: ignore[union-attr]
        if name in assigned:
            continue
        keys: dict[str, Any] = {}
        literal = True
        if call.args:
            if len(call.args) == 1 and isinstance(call.args[0], ast.Dict) and not call.keywords \
                    and all(isinstance(k, ast.Constant) and isinstance(k.value, str) for k in call.args[0].keys):
                pairs = zip(call.args[0].keys, call.args[0].values)
                items = [(k.value, v) for k, v in pairs]  # type: ignore[union-attr]
            else:
                if len(call.args) > 1 or call.keywords or not isinstance(call.args[0], (ast.Name, ast.Dict, ast.Call)):
                    problems.append(f"line {call.lineno}: call tools with keyword arguments: {name}(arg=...)")
                continue
        else:
            if any(k.arg is None for k in call.keywords):
                continue
            items = [(k.arg, k.value) for k in call.keywords]  # type: ignore[misc]
        for key, value in items:
            try:
                keys[key] = ast.literal_eval(value)
            except (ValueError, TypeError, SyntaxError, MemoryError, RecursionError):
                keys[key] = None
                literal = False
        try:
            real, args = host.validate(name, keys, not literal)
            if literal and host.guard is not None:
                host.guard(real, args)
        except ValueError as exc:
            problems.append(f"line {call.lineno}: {name}: {exc}")
        except Exception as exc:  # noqa: BLE001 - harness refusal before anything runs
            problems.append(f"line {call.lineno}: {name}: refused: {exc}")
    if problems:
        raise ScriptInvalid(problems[:12])
    return tree


# --------------------------------------------------------------------------------------------- interpreter

def _private_result(value: Any) -> Any:
    """Keep script mutations private even when a full encoded copy of a receipt will not fit."""
    try:
        return json.loads(json.dumps(value, default=str))
    except MemoryError:
        pass  # Release the failed encoder's traceback before allocating a fallback.
    # Copy only plain JSON containers. Never leak a server-side object into the interpreter.
    def clone(v):
        if type(v) is dict and all(type(k) is str for k in v):
            return {k: clone(item) for k, item in v.items()}
        if type(v) in (list, tuple):
            return [clone(item) for item in v]
        if v is None or type(v) in (str, bool, int, float):
            return v
        raise MemoryError
    return clone(value)


class _Interp:
    def __init__(self, host: Host, limits: Limits):
        self.host, self.lim = host, limits
        self.steps = self.iters = self.alloc = 0
        self.t0 = time.monotonic()
        self.line = 0
        self.calls_run = self.writes_ok = self.calls_failed = 0
        self.log: list[dict[str, Any]] = []
        self.receipts = Receipt()
        self.handled: list[dict[str, Any]] = []   # failed tool calls the script caught (full detail)
        self.printed: list[str] = []
        self.printed_chars = 0
        self.active: list[int] = []   # ids of function nodes currently running (recursion guard)
        self.handling: list[_Raised] = []
        self.queue: list[tuple[str, dict[str, Any], _Pending, int]] = []   # deferred tool calls (d40)
        self.deferred_prints: list[tuple[str, ast.Call, _Env]] = []
        self.flushes = 0
        self.try_depth = 0

    # ---- budgets
    def tick(self, node: ast.AST | None = None, n: int = 1) -> None:
        if node is not None:
            self.line = getattr(node, "lineno", self.line)
        self.steps += n
        if self.steps > self.lim.max_steps:
            raise _Abort("budget", f"step budget exceeded ({self.lim.max_steps} evaluation steps)")
        if self.steps & 0xFF == 0 or n > 1:
            self.check_time()

    def check_time(self) -> None:
        if time.monotonic() - self.t0 > self.lim.max_seconds:
            raise _Abort("budget", f"time budget exceeded ({self.lim.max_seconds:g} s)")

    def iterate(self) -> None:
        self.iters += 1
        if self.iters > self.lim.max_iterations:
            raise _Abort("budget", f"loop budget exceeded ({self.lim.max_iterations} iterations in total)")
        self.tick()

    def charge(self, value: Any) -> Any:
        """Size checks for a value the script just created."""
        if isinstance(value, (str, list, tuple, dict, set)):
            n = len(value)
            if n > self.lim.max_len:
                raise _Raised("ValueError", {"error": f"value too large ({n} > {self.lim.max_len} items/characters)"})
            self.alloc += n
            if self.alloc > self.lim.max_alloc:
                raise _Abort("budget", f"memory budget exceeded ({self.lim.max_alloc} items/characters created)")
        elif isinstance(value, int) and not isinstance(value, bool) and value.bit_length() > self.lim.max_int_bits:
            raise _Raised("OverflowError", {"error": f"integer larger than {self.lim.max_int_bits} bits"})
        return value

    def walk_budget(self, *values: Any) -> None:
        """Bound the native cost of ==, in, sort, hash: walk the operands (tree size, no memo) with a budget."""
        budget, maxd = self.lim.max_walk, self.lim.max_walk_depth
        stack = [(v, 0) for v in values if isinstance(v, _CONTAINERS)]
        seen = 0
        while stack:
            v, d = stack.pop()
            seen += 1
            if seen > budget or d > maxd:
                raise _Raised("ValueError", {"error": "values too large or too deeply nested to compare/hash/sort"})
            items = v.values() if isinstance(v, dict) else v
            if isinstance(v, dict):
                stack.extend((k, d + 1) for k in v.keys() if isinstance(k, tuple))
            seen += len(v)
            stack.extend((x, d + 1) for x in items if isinstance(x, _CONTAINERS))
        self.tick(n=max(1, seen // 16))

    # ---- rendering (bounded; used by str(), print, f-strings, results)
    def render_clipped(self, value: Any, limit: int) -> str:
        """Text of `value`, cut at `limit` characters with a marker instead of failing (print never fails)."""
        try:
            return self.render(value, limit)
        except _Raised:
            try:
                head = self.render(value, 10 ** 9)[:limit]
            except (_Raised, OverflowError, RecursionError):
                head = f"<{_kind(value)}>"
            return head + f" ...[cut at {limit} chars]"

    def _keep_print(self, text: str) -> None:
        """Deploy 29 (blind g1/g2): one long print must not push later prints (ids) out or stop the script.
        Each print is capped; when the total is over budget, the longest kept prints are shortened first, then the
        oldest middle prints are dropped (the first and the latest stay)."""
        cap = max(200, self.lim.max_printed_chars // 8)
        if len(text) > cap:
            text = text[:cap] + f" ...[+{len(text) - cap} chars cut]"
        self.printed.append(text)
        budget = self.lim.max_printed_chars
        while sum(map(len, self.printed)) > budget:
            longest = max(range(len(self.printed)), key=lambda i: len(self.printed[i]))
            if len(self.printed[longest]) > 240:
                t = self.printed[longest]
                self.printed[longest] = t[:200] + f" ...[+{len(t) - 200} chars cut]"
                continue
            if len(self.printed) <= 3:
                break
            # drop the oldest print after the first; one marker counts every dropped print
            self._prints_dropped = getattr(self, "_prints_dropped", 0) + 1
            has_marker = self.printed[1].startswith("...(") and self.printed[1].endswith("dropped)")
            del self.printed[2 if has_marker else 1]
            marker = f"...({self._prints_dropped} earlier print(s) dropped)"
            if has_marker:
                self.printed[1] = marker
            else:
                self.printed.insert(1, marker)

    def render(self, value: Any, limit: int, as_repr: bool = False) -> str:
        out: list[str] = []
        size = 0
        nodes = 0

        def emit(s: str) -> None:
            nonlocal size
            size += len(s)
            if size > limit:
                raise OverflowError
            out.append(s)

        def go(v: Any, d: int) -> None:
            nonlocal nodes
            nodes += 1
            if nodes > self.lim.max_walk or d > self.lim.max_walk_depth:
                raise OverflowError
            if isinstance(v, str):
                emit(repr(v) if as_repr or d else v)
            elif isinstance(v, (bool, int, float, type(None))):
                emit(repr(v))
            elif isinstance(v, (list, tuple, set)):
                o, c = ("[", "]") if isinstance(v, list) else ("(", ")") if isinstance(v, tuple) else ("{", "}")
                emit(o)
                for i, x in enumerate(v):
                    if i:
                        emit(", ")
                    go(x, d + 1)
                if isinstance(v, tuple) and len(v) == 1:
                    emit(",")
                emit(c)
            elif isinstance(v, dict):
                emit("{")
                for i, (k, x) in enumerate(v.items()):
                    if i:
                        emit(", ")
                    go(k, d + 1)
                    emit(": ")
                    go(x, d + 1)
                emit("}")
            else:
                emit(f"<{_kind(v)}>")

        try:
            go(value, 0)
        except OverflowError:
            raise _Raised("ValueError", {"error": "value too large to turn into text"}) from None
        self.tick(n=max(1, nodes // 16))
        return "".join(out)

    def to_json(self, value: Any, what: str) -> Any:
        """Plain JSON copy for tool arguments and the result (tuples -> lists; sets/functions refused)."""
        nodes = 0

        def go(v: Any, d: int) -> Any:
            nonlocal nodes
            nodes += 1
            if nodes > self.lim.max_walk or d > self.lim.max_walk_depth:
                raise _Raised("ValueError", {"error": f"{what} too large or too deeply nested"})
            if v is None or isinstance(v, (bool, int, str)):
                return v
            if isinstance(v, float):
                if not math.isfinite(v):
                    raise _Raised("ValueError", {"error": f"{what} contains {v!r}, which JSON cannot carry"})
                return v
            if isinstance(v, (list, tuple)):
                return [go(x, d + 1) for x in v]
            if isinstance(v, dict):
                out = {}
                for k, x in v.items():
                    if not isinstance(k, (str, int, float, bool)) and k is not None:
                        raise _Raised("TypeError", {"error": f"{what}: dict keys must be strings or numbers"})
                    out[k if isinstance(k, str) else self.render(k, 200)] = go(x, d + 1)
                return out
            if isinstance(v, set):
                raise _Raised("TypeError", {"error": f"{what}: use a list instead of a set"})
            raise _Raised("TypeError", {"error": f"{what}: a {_kind(v)} cannot be sent or returned"})

        out = go(value, 0)
        self.tick(n=max(1, nodes // 16))
        return out

    # ---- statements
    async def block(self, stmts: list[ast.stmt], env: _Env) -> None:
        for s in stmts:
            await self.stmt(s, env)

    async def stmt(self, node: ast.stmt, env: _Env) -> None:
        self.tick(node)
        if isinstance(node, ast.Expr):
            if self.host.plan is not None and isinstance(node.value, ast.Call):
                if await self.defer_print(node.value, env):
                    return
                await self.call(node.value, env, defer=True)
            else:
                await self.expr(node.value, env)
        elif isinstance(node, ast.Assign):
            if (self.host.plan is not None and isinstance(node.value, ast.Call) and len(node.targets) == 1
                    and isinstance(node.targets[0], ast.Name)):
                env.vars[node.targets[0].id] = await self.call(node.value, env, defer=True)
                return
            value = await self.expr(node.value, env)
            for t in node.targets:
                await self.assign(t, value, env)
        elif isinstance(node, ast.AugAssign):
            await self.augassign(node, env)
        elif isinstance(node, ast.If):
            await self.block(node.body if _truth(await self.expr(node.test, env)) else node.orelse, env)
        elif isinstance(node, ast.For):
            items = self.iterable(await self.expr(node.iter, env))
            broke = False
            for item in items:
                self.iterate()
                await self.assign(node.target, item, env)
                try:
                    await self.block(node.body, env)
                except _Break:
                    broke = True
                    break
                except _Continue:
                    continue
            if not broke:
                await self.block(node.orelse, env)
        elif isinstance(node, ast.While):
            broke = False
            while _truth(await self.expr(node.test, env)):
                self.iterate()
                try:
                    await self.block(node.body, env)
                except _Break:
                    broke = True
                    break
                except _Continue:
                    continue
            if not broke:
                await self.block(node.orelse, env)
        elif isinstance(node, ast.Break):
            raise _Break
        elif isinstance(node, ast.Continue):
            raise _Continue
        elif isinstance(node, ast.Pass):
            pass
        elif isinstance(node, ast.Return):
            raise _Return(None if node.value is None else await self.expr(node.value, env))
        elif isinstance(node, ast.FunctionDef):
            env.vars[node.name] = _Func(node, env, node.name)
        elif isinstance(node, ast.Try):
            await self.try_(node, env)
        elif isinstance(node, ast.Raise):
            if node.exc is None:
                if not self.handling:
                    raise _Raised("RuntimeError", {"error": "bare 'raise' outside except"})
                raise self.handling[-1]
            call = node.exc
            assert isinstance(call, ast.Call) and isinstance(call.func, ast.Name)
            msg = await self.expr(call.args[0], env) if call.args else ""
            raise _Raised(call.func.id, {"error": msg if isinstance(msg, str) else self.render(msg, 2000)})
        elif isinstance(node, ast.Assert):
            if not _truth(await self.expr(node.test, env)):
                msg = await self.expr(node.msg, env) if node.msg is not None else "assertion failed"
                raise _Raised("AssertionError", {"error": msg if isinstance(msg, str) else self.render(msg, 2000)})
        elif isinstance(node, ast.Delete):
            for t in node.targets:
                await self.delete(t, env)
        else:  # pragma: no cover - check() rejects everything else
            raise _Abort("invalid", f"line {self.line}: '{type(node).__name__}' is not available")

    async def try_(self, node: ast.Try, env: _Env) -> None:
        # deferred calls before the try are sent first: their failure belongs to the line that made them, not to
        # this try's handlers
        await self.flush()
        try:
            try:
                self.try_depth += 1
                try:
                    await self.block(node.body, env)
                finally:
                    self.try_depth -= 1
            except _Raised as exc:
                for h in node.handlers:
                    if _matches(h, exc):
                        if h.name:
                            env.vars[h.name] = exc.info
                        if exc.kind == "ToolFailed" and len(self.handled) < self.lim.max_failures_kept:
                            self.handled.append({"line": self.line, **exc.info})
                        self.handling.append(exc)
                        try:
                            await self.block(h.body, env)
                        finally:
                            self.handling.pop()
                        break
                else:
                    raise
            else:
                await self.block(node.orelse, env)
        except _Abort as exc:
            if exc.kind == "deferred" and node.finalbody:
                # Let explicit cleanup use the same handoff/ownership checks.
                await self.block(node.finalbody, env)
            raise  # a budget or harness stop still runs no more script code
        except BaseException:
            if node.finalbody:
                failed_line = self.line
                await self.block(node.finalbody, env)
                self.line = failed_line
            raise
        if node.finalbody:
            await self.block(node.finalbody, env)

    async def assign(self, target: ast.expr, value: Any, env: _Env) -> None:
        if isinstance(target, ast.Name):
            env.vars[target.id] = value
        elif isinstance(target, (ast.Tuple, ast.List)):
            items = self.iterable(value)
            if len(items) != len(target.elts):
                raise _Raised("ValueError", {"error": f"cannot unpack {len(items)} values into {len(target.elts)} names"})
            for t, v in zip(target.elts, items):
                await self.assign(t, v, env)
        elif isinstance(target, ast.Subscript):
            obj = await self.expr(target.value, env)
            key = await self.expr(target.slice, env)
            self.setitem(obj, key, value)
        else:  # pragma: no cover
            raise _Raised("TypeError", {"error": "cannot assign to this"})

    def setitem(self, obj: Any, key: Any, value: Any) -> None:
        if isinstance(obj, dict):
            self.key_ok(key)
            obj[key] = value
            self.charge_container(obj)
        elif isinstance(obj, list):
            if not isinstance(key, int) or isinstance(key, bool):
                raise _Raised("TypeError", {"error": "list index must be an integer"})
            try:
                obj[key] = value
            except IndexError as exc:
                raise _Raised("IndexError", {"error": str(exc)}) from None
        else:
            raise _Raised("TypeError", {"error": f"cannot set items on a {_kind(obj)}"})

    def charge_container(self, obj: Any) -> None:
        if len(obj) > self.lim.max_len:
            raise _Raised("ValueError", {"error": f"value too large (> {self.lim.max_len} items)"})

    def key_ok(self, key: Any) -> None:
        if isinstance(key, tuple):
            self.walk_budget(key)
        elif not isinstance(key, (str, int, float, bool, type(None))):
            raise _Raised("TypeError", {"error": f"a {_kind(key)} cannot be a dict key or set item"})

    async def augassign(self, node: ast.AugAssign, env: _Env) -> None:
        rhs = await self.expr(node.value, env)
        t = node.target
        if isinstance(t, ast.Name):
            holder = env.find(t.id)
            if holder is None:
                raise _Raised("NameError", {"error": f"name '{t.id}' is not defined"})
            cur = holder.vars[t.id]
            if isinstance(cur, _Pending):
                cur = await self.force(cur)
            env.vars[t.id] = self.binop(node.op, cur, rhs)
        elif isinstance(t, ast.Subscript):
            obj = await self.expr(t.value, env)
            key = await self.expr(t.slice, env)
            self.setitem(obj, key, self.binop(node.op, self.getitem(obj, key), rhs))
        else:  # pragma: no cover
            raise _Raised("TypeError", {"error": "cannot assign to this"})

    async def delete(self, target: ast.expr, env: _Env) -> None:
        if isinstance(target, ast.Name):
            holder = env.find(target.id)
            if holder is None:
                raise _Raised("NameError", {"error": f"name '{target.id}' is not defined"})
            del holder.vars[target.id]
        elif isinstance(target, ast.Subscript):
            obj = await self.expr(target.value, env)
            key = await self.expr(target.slice, env)
            if isinstance(obj, (list, dict)):
                try:
                    del obj[key]
                except (KeyError, IndexError, TypeError) as exc:
                    raise _Raised(type(exc).__name__, {"error": str(exc)}) from None
            else:
                raise _Raised("TypeError", {"error": f"cannot delete items of a {_kind(obj)}"})
        else:
            raise _Raised("TypeError", {"error": "cannot delete this"})

    def iterable(self, value: Any) -> list[Any]:
        if isinstance(value, (list, tuple, str)):
            return list(value)
        if isinstance(value, dict):
            return list(value.keys())
        if isinstance(value, set):
            return list(value)
        raise _Raised("TypeError", {"error": f"a {_kind(value)} is not iterable"})

    # ---- expressions
    async def expr(self, node: ast.expr, env: _Env) -> Any:  # noqa: C901 - one dispatch over node types
        self.tick(node)
        if isinstance(node, ast.Constant):
            return node.value
        if isinstance(node, ast.Name):
            holder = env.find(node.id)
            if holder is not None:
                v = holder.vars[node.id]
                return await self.force(v) if isinstance(v, _Pending) else v
            if node.id in ("True", "False", "None"):  # pragma: no cover - parsed as Constant
                return {"True": True, "False": False, "None": None}[node.id]
            if node.id == "math":
                return _MATH_NS
            if node.id in BUILTIN_NAMES:
                return _Builtin(node.id)
            if node.id in self.host.names:
                return _Tool(node.id)
            raise _Raised("NameError", {"error": f"name '{node.id}' is not defined"})
        if isinstance(node, ast.BinOp):
            return self.binop(node.op, await self.expr(node.left, env), await self.expr(node.right, env))
        if isinstance(node, ast.UnaryOp):
            v = await self.expr(node.operand, env)
            if isinstance(node.op, ast.Not):
                return not _truth(v)
            if not isinstance(v, (int, float)):
                raise _Raised("TypeError", {"error": f"bad operand for unary operator: {_kind(v)}"})
            if isinstance(node.op, ast.USub):
                return -v
            if isinstance(node.op, ast.UAdd):
                return +v
            if isinstance(v, float):
                raise _Raised("TypeError", {"error": "~ needs an integer"})
            return ~v
        if isinstance(node, ast.BoolOp):
            last: Any = None
            for v_node in node.values:
                last = await self.expr(v_node, env)
                if isinstance(node.op, ast.And) and not _truth(last):
                    return last
                if isinstance(node.op, ast.Or) and _truth(last):
                    return last
            return last
        if isinstance(node, ast.Compare):
            left = await self.expr(node.left, env)
            for op, right_node in zip(node.ops, node.comparators):
                right = await self.expr(right_node, env)
                if not self.compare(op, left, right):
                    return False
                left = right
            return True
        if isinstance(node, ast.IfExp):
            return await self.expr(node.body if _truth(await self.expr(node.test, env)) else node.orelse, env)
        if isinstance(node, ast.Call):
            return await self.call(node, env)
        if isinstance(node, ast.Attribute):
            obj = await self.expr(node.value, env)
            return self.attribute(obj, node.attr)
        if isinstance(node, ast.Subscript):
            obj = await self.expr(node.value, env)
            return self.getitem(obj, await self.expr(node.slice, env))
        if isinstance(node, ast.Slice):
            parts = [None if p is None else await self.expr(p, env) for p in (node.lower, node.upper, node.step)]
            if any(p is not None and (not isinstance(p, int) or isinstance(p, bool)) for p in parts):
                raise _Raised("TypeError", {"error": "slice bounds must be integers"})
            return slice(*parts)
        if isinstance(node, (ast.List, ast.Tuple, ast.Set)):
            items: list[Any] = []
            for elt in node.elts:
                if isinstance(elt, ast.Starred):
                    items.extend(self.iterable(await self.expr(elt.value, env)))
                else:
                    items.append(await self.expr(elt, env))
            if isinstance(node, ast.List):
                return self.charge(items)
            if isinstance(node, ast.Tuple):
                return self.charge(tuple(items))
            for x in items:
                self.key_ok(x)
            return self.charge(set(items))
        if isinstance(node, ast.Dict):
            out: dict[Any, Any] = {}
            for k_node, v_node in zip(node.keys, node.values):
                if k_node is None:
                    other = await self.expr(v_node, env)
                    if not isinstance(other, dict):
                        raise _Raised("TypeError", {"error": "** needs a dict"})
                    out.update(other)
                else:
                    k = await self.expr(k_node, env)
                    self.key_ok(k)
                    out[k] = await self.expr(v_node, env)
            return self.charge(out)
        if isinstance(node, (ast.ListComp, ast.SetComp, ast.GeneratorExp, ast.DictComp)):
            return await self.comprehension(node, env)
        if isinstance(node, ast.JoinedStr):
            parts = []
            for v in node.values:
                if isinstance(v, ast.Constant):
                    parts.append(str(v.value))
                else:
                    parts.append(await self.formatted(v, env))  # type: ignore[arg-type]
            return self.charge("".join(parts))
        if isinstance(node, ast.FormattedValue):
            return await self.formatted(node, env)
        if isinstance(node, ast.Lambda):
            return _Func(node, env, "<lambda>")
        if isinstance(node, ast.NamedExpr):
            v = await self.expr(node.value, env)
            env.vars[node.target.id] = v
            return v
        raise _Raised("TypeError", {"error": f"'{type(node).__name__}' is not available"})  # pragma: no cover

    async def formatted(self, node: ast.FormattedValue, env: _Env) -> str:
        v = await self.expr(node.value, env)
        spec = ""
        if node.format_spec is not None:
            spec = await self.expr(node.format_spec, env)
            if len(spec) > 16 or any(int(n) > 200 for n in _numbers(spec)):
                raise _Raised("ValueError", {"error": f"format spec '{spec[:20]}' not available (width/precision <= 200)"})
        if node.conversion in (ord("r"), ord("a")):
            v = self.render(v, self.lim.max_len, as_repr=True)
        elif node.conversion == ord("s") or not isinstance(v, (int, float, str)) or isinstance(v, bool):
            v = self.render(v, self.lim.max_len)
        try:
            return format(v, spec)
        except (ValueError, TypeError) as exc:
            raise _Raised("ValueError", {"error": f"format: {exc}"}) from None

    async def comprehension(self, node: Any, env: _Env) -> Any:
        scope = _Env(env)
        out_list: list[Any] = []
        out_dict: dict[Any, Any] = {}

        async def level(i: int) -> None:
            if i == len(node.generators):
                if isinstance(node, ast.DictComp):
                    k = await self.expr(node.key, scope)
                    self.key_ok(k)
                    out_dict[k] = await self.expr(node.value, scope)
                    if len(out_dict) > self.lim.max_len:
                        self.charge_container(out_dict)
                else:
                    out_list.append(await self.expr(node.elt, scope))
                    if len(out_list) > self.lim.max_len:
                        self.charge_container(out_list)
                return
            gen = node.generators[i]
            for item in self.iterable(await self.expr(gen.iter, scope)):
                self.iterate()
                await self.assign(gen.target, item, scope)
                ok = True
                for cond in gen.ifs:
                    if not _truth(await self.expr(cond, scope)):
                        ok = False
                        break
                if ok:
                    await level(i + 1)

        await level(0)
        if isinstance(node, ast.DictComp):
            return self.charge(out_dict)
        if isinstance(node, ast.SetComp):
            for x in out_list:
                self.key_ok(x)
            return self.charge(set(out_list))
        return self.charge(out_list)

    # ---- operators
    def binop(self, op: ast.operator, a: Any, b: Any) -> Any:
        if not isinstance(a, _VALUE_TYPES) or not isinstance(b, _VALUE_TYPES):
            raise _Raised("TypeError", {"error": f"unsupported operand types: {_kind(a)} and {_kind(b)}"})
        lim = self.lim
        seqs = (str, list, tuple)
        if isinstance(op, ast.Add) and isinstance(a, seqs) and isinstance(b, seqs):
            if len(a) + len(b) > lim.max_len:
                raise _Raised("ValueError", {"error": f"value too large (> {lim.max_len})"})
        elif isinstance(op, ast.Mult):
            seq, n = (a, b) if isinstance(a, seqs) else (b, a) if isinstance(b, seqs) else (None, None)
            if seq is not None and isinstance(n, int) and len(seq) * max(n, 0) > lim.max_len:
                raise _Raised("ValueError", {"error": f"value too large (> {lim.max_len})"})
            if _isint(a) and _isint(b) and a.bit_length() + b.bit_length() > lim.max_int_bits:
                raise _Raised("OverflowError", {"error": f"integer larger than {lim.max_int_bits} bits"})
        elif isinstance(op, ast.Pow):
            if _isint(a) and _isint(b) and b > 0 and abs(a) > 1 and a.bit_length() * b > lim.max_int_bits:
                raise _Raised("OverflowError", {"error": f"integer larger than {lim.max_int_bits} bits"})
        elif isinstance(op, ast.LShift):
            if _isint(a) and _isint(b) and a.bit_length() + b > lim.max_int_bits:
                raise _Raised("OverflowError", {"error": f"integer larger than {lim.max_int_bits} bits"})
        elif isinstance(op, ast.Mod) and isinstance(a, str):
            raise _Raised("TypeError", {"error": "'%' formatting is not available; use f-strings"})
        fn = _BINOPS.get(type(op))
        if fn is None:  # pragma: no cover
            raise _Raised("TypeError", {"error": "operator not available"})
        try:
            result = fn(a, b)
        except (TypeError, ValueError, ZeroDivisionError, OverflowError, ArithmeticError) as exc:
            raise _Raised(type(exc).__name__, {"error": str(exc)}) from None
        return self.charge(result)

    def compare(self, op: ast.cmpop, a: Any, b: Any) -> bool:
        if isinstance(op, (ast.Is, ast.IsNot)):
            r = a is b
            return r if isinstance(op, ast.Is) else not r
        if isinstance(a, _CONTAINERS) or isinstance(b, _CONTAINERS):
            self.walk_budget(a, b)
        try:
            if isinstance(op, (ast.In, ast.NotIn)):
                if not isinstance(b, (str, list, tuple, dict, set)):
                    raise _Raised("TypeError", {"error": f"'in' needs a str/list/tuple/dict/set, not {_kind(b)}"})
                if isinstance(b, (dict, set)):
                    self.key_ok(a)
                r = a in b
                return r if isinstance(op, ast.In) else not r
            return bool(_CMPOPS[type(op)](a, b))
        except TypeError as exc:
            raise _Raised("TypeError", {"error": str(exc)}) from None

    def getitem(self, obj: Any, key: Any) -> Any:
        try:
            if isinstance(obj, dict):
                self.key_ok(key)
                return obj[key]
            if isinstance(obj, (list, tuple, str)):
                if isinstance(key, slice):
                    return self.charge(obj[key])
                if not isinstance(key, int) or isinstance(key, bool):
                    raise _Raised("TypeError", {"error": f"{_kind(obj)} indices must be integers, not {_kind(key)}"})
                return obj[key]
        except KeyError:
            avail = ", ".join(map(str, list(obj.keys())[:20]))
            raise _Raised("KeyError", {"error": f"key {key!r} not found; available keys: {avail}"}) from None
        except IndexError:
            raise _Raised("IndexError", {"error": f"index {key} out of range (length {len(obj)})"}) from None
        raise _Raised("TypeError", {"error": f"a {_kind(obj)} cannot be indexed"})

    def attribute(self, obj: Any, name: str) -> Any:
        if obj is _MATH_NS:
            if name not in _MATH:
                raise _Raised("NameError", {"error": f"math.{name} is not available"})
            v = _MATH[name]
            return v if isinstance(v, float) else _Builtin("math." + name)
        table = _methods_for(obj)
        if table is None or name not in table:
            raise _Raised("TypeError", {"error": f"a {_kind(obj)} has no method '{name}'"})
        return _Method(obj, name)

    # ---- calls
    async def call(self, node: ast.Call, env: _Env, defer: bool = False) -> Any:
        fn = await self.expr(node.func, env)
        args: list[Any] = []
        for a in node.args:
            if isinstance(a, ast.Starred):
                args.extend(self.iterable(await self.expr(a.value, env)))
            else:
                args.append(await self.expr(a, env))
        kwargs: dict[str, Any] = {}
        for k in node.keywords:
            v = await self.expr(k.value, env)
            if k.arg is None:
                if not isinstance(v, dict) or not all(isinstance(x, str) for x in v):
                    raise _Raised("TypeError", {"error": "** needs a dict with string keys"})
                kwargs.update(v)
            else:
                kwargs[k.arg] = v
        if defer and isinstance(fn, _Tool) and self.try_depth == 0:
            if args:
                if len(args) != 1 or not isinstance(args[0], dict) or kwargs:
                    raise _Raised("TypeError", {"error": f"call tools with keyword arguments: {fn.name}(arg=...)"})
                kwargs = dict(args[0])
            return await self.tool(fn.name, kwargs, defer=True)
        return await self.invoke(fn, args, kwargs)

    async def invoke(self, fn: Any, args: list[Any], kwargs: dict[str, Any]) -> Any:
        if isinstance(fn, _Tool):
            if args:
                if len(args) != 1 or not isinstance(args[0], dict) or kwargs:
                    raise _Raised("TypeError", {"error": f"call tools with keyword arguments: {fn.name}(arg=...)"})
                kwargs = dict(args[0])
            return await self.tool(fn.name, kwargs)
        if isinstance(fn, _Func):
            return await self.user_call(fn, args, kwargs)
        if isinstance(fn, _Builtin):
            return await self.builtin(fn.name, args, kwargs)
        if isinstance(fn, _Method):
            return await self.method(fn.obj, fn.name, args, kwargs)
        raise _Raised("TypeError", {"error": f"a {_kind(fn)} is not callable"})

    async def user_call(self, fn: _Func, args: list[Any], kwargs: dict[str, Any]) -> Any:
        key = id(fn.node)
        if key in self.active:
            raise _Raised("RuntimeError", {"error": f"recursion is not available ('{fn.name}' called itself)"})
        if len(self.active) >= self.lim.max_func_depth:
            raise _Abort("budget", f"functions nested deeper than {self.lim.max_func_depth}")
        params = fn.node.args
        names = [a.arg for a in params.args]
        defaults = params.defaults
        if len(args) > len(names):
            raise _Raised("TypeError", {"error": f"{fn.name}() takes {len(names)} arguments, got {len(args)}"})
        scope = _Env(fn.env)
        for n, v in zip(names, args):
            scope.vars[n] = v
        for k, v in kwargs.items():
            if k not in names or k in scope.vars:
                raise _Raised("TypeError", {"error": f"{fn.name}() got an unexpected or repeated argument '{k}'"})
            scope.vars[k] = v
        first_default = len(names) - len(defaults)
        for i, n in enumerate(names):
            if n not in scope.vars:
                if i < first_default:
                    raise _Raised("TypeError", {"error": f"{fn.name}() missing argument '{n}'"})
                scope.vars[n] = await self.expr(defaults[i - first_default], fn.env)
        self.active.append(key)
        try:
            if isinstance(fn.node, ast.Lambda):
                return await self.expr(fn.node.body, scope)
            try:
                await self.block(fn.node.body, scope)
            except _Return as r:
                return r.value
            return None
        finally:
            self.active.pop()

    async def apply(self, fn: Any, *args: Any) -> Any:
        return await self.invoke(fn, list(args), {})

    async def keyed(self, items: list[Any], key: Any) -> list[Any]:
        if key is None:
            return items
        out = []
        for x in items:
            self.iterate()
            out.append(await self.apply(key, x))
        return out

    def sort_list(self, items: list[Any], keys: list[Any], reverse: bool) -> list[Any]:
        self.walk_budget(keys)
        order = list(range(len(items)))
        try:
            order.sort(key=cmp_to_key(lambda i, j: (keys[i] > keys[j]) - (keys[i] < keys[j])), reverse=bool(reverse))
        except TypeError as exc:
            raise _Raised("TypeError", {"error": f"cannot sort: {exc}"}) from None
        return [items[i] for i in order]

    async def builtin(self, name: str, args: list[Any], kw: dict[str, Any]) -> Any:  # noqa: C901
        try:
            if name.startswith("math."):
                fn = _MATH[name[5:]]
                for a in args:
                    if not isinstance(a, (int, float)):
                        raise _Raised("TypeError", {"error": f"{name}() needs numbers"})
                if fn in (math.floor, math.ceil, math.trunc) and args and isinstance(args[0], float) \
                        and not math.isfinite(args[0]):
                    raise _Raised("ValueError", {"error": f"{name}() of {args[0]}"})
                return self.charge(fn(*args, **kw))
            if name == "print":
                sep = kw.get("sep", " ")
                text = (sep if isinstance(sep, str) else " ").join(
                    a if isinstance(a, str) else self.render_clipped(a, self.lim.max_printed_chars) for a in args)
                self.printed_chars += len(text)
                self._keep_print(text)
                return None
            if name == "type":
                if len(args) != 1 or kw:
                    raise _Raised("TypeError", {"error": "type() takes exactly one argument"})
                return _Builtin(_TYPE_OF.get(type(args[0])) or _kind(args[0]))
            if name == "isinstance":
                if len(args) != 2 or kw:
                    raise _Raised("TypeError", {"error": "isinstance() takes 2 arguments"})
                spec = args[1] if isinstance(args[1], tuple) else (args[1],)
                classes = []
                for t in spec:
                    if not isinstance(t, _Builtin) or t.name not in _TYPE_CLASSES:
                        raise _Raised("TypeError", {"error": "isinstance() arg 2 must be a type or tuple of types "
                                                             "(bool int float str list tuple dict set)"})
                    classes.append(_TYPE_CLASSES[t.name])
                return isinstance(args[0], tuple(classes))
            if name == "len":
                if not isinstance(args[0], (str, list, tuple, dict, set)):
                    raise _Raised("TypeError", {"error": f"len() of a {_kind(args[0])}"})
                return len(args[0])
            if name == "range":
                if not all(_isint(a) for a in args) or not 1 <= len(args) <= 3:
                    raise _Raised("TypeError", {"error": "range() needs 1-3 integers"})
                r = range(*args)
                if len(r) > self.lim.max_len:
                    raise _Raised("ValueError", {"error": f"range of {len(r)} > {self.lim.max_len}"})
                return self.charge(list(r))
            if name in ("min", "max"):
                items = self.iterable(args[0]) if len(args) == 1 else list(args)
                if not items:
                    if "default" in kw:
                        return kw["default"]
                    raise _Raised("ValueError", {"error": f"{name}() of an empty sequence"})
                keys = await self.keyed(items, kw.get("key"))
                ordered = self.sort_list(items, keys, name == "max")
                return ordered[0]
            if name == "sorted":
                items = self.iterable(args[0])
                return self.charge(self.sort_list(items, await self.keyed(items, kw.get("key")), kw.get("reverse", False)))
            if name == "sum":
                items = self.iterable(args[0])
                total = args[1] if len(args) > 1 else kw.get("start", 0)
                for x in items:
                    total = self.binop(ast.Add(), total, x)
                return total
            if name in ("map", "filter"):
                fn, items = args[0], self.iterable(args[1])
                if name == "map":
                    return self.charge([await self.apply(fn, x) for x in items])
                out = []
                for x in items:
                    self.iterate()
                    if _truth(x if fn is None else await self.apply(fn, x)):
                        out.append(x)
                return self.charge(out)
            if name == "enumerate":
                start = args[1] if len(args) > 1 else kw.get("start", 0)
                return self.charge([(i + start, x) for i, x in enumerate(self.iterable(args[0]))])
            if name == "zip":
                return self.charge(list(zip(*(self.iterable(a) for a in args))))
            if name == "reversed":
                return self.charge(list(reversed(self.iterable(args[0]))))
            if name in ("any", "all"):
                items = self.iterable(args[0])
                return any(_truth(x) for x in items) if name == "any" else all(_truth(x) for x in items)
            if name in ("str", "repr"):
                if not args:
                    return ""
                return self.charge(self.render(args[0], self.lim.max_len, as_repr=name == "repr"))
            if name == "bool":
                return _truth(args[0]) if args else False
            if name == "int":
                if args and isinstance(args[0], float) and not math.isfinite(args[0]):
                    raise _Raised("ValueError", {"error": f"int() of {args[0]}"})
                if args and not isinstance(args[0], (int, float, str)):
                    raise _Raised("TypeError", {"error": f"int() of a {_kind(args[0])}"})
                return self.charge(int(*args))
            if name == "float":
                if args and not isinstance(args[0], (int, float, str)):
                    raise _Raised("TypeError", {"error": f"float() of a {_kind(args[0])}"})
                return float(*args)
            if name == "abs":
                if not isinstance(args[0], (int, float)):
                    raise _Raised("TypeError", {"error": f"abs() of a {_kind(args[0])}"})
                return abs(args[0])
            if name == "round":
                if not isinstance(args[0], (int, float)) or (len(args) > 1 and (not _isint(args[1]) or abs(args[1]) > 100)):
                    raise _Raised("TypeError", {"error": "round(number, digits) with |digits| <= 100"})
                return round(*args)
            if name == "divmod":
                if not all(isinstance(a, (int, float)) for a in args):
                    raise _Raised("TypeError", {"error": "divmod() needs numbers"})
                return divmod(*args)
            if name == "pow":
                if len(args) == 2:
                    return self.binop(ast.Pow(), args[0], args[1])
                if len(args) == 3 and all(_isint(a) for a in args) and args[2]:
                    return pow(*args)
                raise _Raised("TypeError", {"error": "pow(base, exp[, mod]) with integers"})
            if name == "chr":
                return chr(args[0]) if _isint(args[0]) else _bad("chr() needs an integer")
            if name == "ord":
                return ord(args[0]) if isinstance(args[0], str) else _bad("ord() needs a 1-character string")
            if name in ("list", "tuple", "set"):
                items = self.iterable(args[0]) if args else []
                if name == "set":
                    for x in items:
                        self.key_ok(x)
                return self.charge({"list": list, "tuple": tuple, "set": set}[name](items))
            if name == "dict":
                out: dict[Any, Any] = {}
                if args:
                    src = args[0]
                    pairs = list(src.items()) if isinstance(src, dict) else [tuple(self.iterable(p)) for p in self.iterable(src)]
                    for p in pairs:
                        if len(p) != 2:
                            raise _Raised("ValueError", {"error": "dict() needs (key, value) pairs"})
                        self.key_ok(p[0])
                        out[p[0]] = p[1]
                out.update(kw)
                return self.charge(out)
        except _Raised:
            raise
        except (TypeError, ValueError, OverflowError, ZeroDivisionError, IndexError, KeyError) as exc:
            raise _Raised(type(exc).__name__, {"error": f"{name}(): {exc}"}) from None
        raise _Raised("NameError", {"error": f"'{name}' is not available"})  # pragma: no cover

    async def method(self, obj: Any, name: str, args: list[Any], kw: dict[str, Any]) -> Any:
        lim = self.lim
        try:
            if isinstance(obj, str):
                if name == "join":
                    items = self.iterable(args[0])
                    if not all(isinstance(x, str) for x in items):
                        raise _Raised("TypeError", {"error": "join() needs a list of strings"})
                    if sum(map(len, items)) + len(obj) * max(len(items) - 1, 0) > lim.max_len:
                        raise _Raised("ValueError", {"error": f"value too large (> {lim.max_len})"})
                elif name == "replace":
                    if len(args) < 2 or not isinstance(args[0], str) or not isinstance(args[1], str):
                        raise _Raised("TypeError", {"error": "replace(old, new) needs two strings"})
                    count = obj.count(args[0]) if args[0] else len(obj) + 1
                    if len(obj) + count * max(len(args[1]) - len(args[0]), 0) > lim.max_len:
                        raise _Raised("ValueError", {"error": f"value too large (> {lim.max_len})"})
                else:
                    for a in [*args, *kw.values()]:
                        if not (isinstance(a, (str, int, type(None)))
                                or (isinstance(a, tuple) and all(isinstance(x, str) for x in a))):
                            raise _Raised("TypeError", {"error": f"str.{name}() got a {_kind(a)}"})
                return self.charge(getattr(obj, name)(*args, **kw))
            if isinstance(obj, list):
                if name == "sort":
                    keys = await self.keyed(obj, kw.get("key"))
                    obj[:] = self.sort_list(list(obj), keys, kw.get("reverse", False))
                    return None
                if name in ("index", "count", "remove"):
                    self.walk_budget(obj, *args)
                if name == "extend":
                    more = self.iterable(args[0])
                    if len(obj) + len(more) > lim.max_len:
                        raise _Raised("ValueError", {"error": f"value too large (> {lim.max_len})"})
                    self.alloc += len(more)
                    obj.extend(more)
                    return None
                if name in ("append", "insert"):
                    self.alloc += 1
                    if self.alloc > lim.max_alloc:
                        raise _Abort("budget", f"memory budget exceeded ({lim.max_alloc} items/characters created)")
                result = getattr(obj, name)(*args, **kw)
                self.charge_container(obj)
                return self.charge(result) if name == "copy" else result
            if isinstance(obj, dict):
                if name in ("get", "pop", "setdefault") and args:
                    self.key_ok(args[0])
                if name in ("keys", "values", "items"):
                    return self.charge(list(getattr(obj, name)()))
                if name == "update":
                    src = args[0] if args else {}
                    if not isinstance(src, dict):
                        raise _Raised("TypeError", {"error": "update() needs a dict"})
                    obj.update(src, **kw)
                    self.charge_container(obj)
                    return None
                result = getattr(obj, name)(*args, **kw)
                return self.charge(result) if name == "copy" else result
            if isinstance(obj, set):
                for a in args:
                    if name in ("add", "discard", "remove"):
                        self.key_ok(a)
                    elif isinstance(a, (list, tuple, set)):
                        for x in a:
                            self.key_ok(x)
                    else:
                        raise _Raised("TypeError", {"error": f"set.{name}() needs a list/tuple/set"})
                result = getattr(obj, name)(*args)
                self.charge_container(obj)
                return self.charge(result) if isinstance(result, set) else result
            if isinstance(obj, tuple):
                self.walk_budget(obj, *args)
                return getattr(obj, name)(*args)
        except _Raised:
            raise
        except (TypeError, ValueError, KeyError, IndexError, OverflowError) as exc:
            raise _Raised(type(exc).__name__, {"error": f".{name}(): {exc}"}) from None
        raise _Raised("TypeError", {"error": f"a {_kind(obj)} has no method '{name}'"})  # pragma: no cover

    # ---- tools
    async def tool(self, name: str, kwargs: dict[str, Any], defer: bool = False) -> Any:
        self.check_time()
        if self.calls_run >= self.lim.max_calls:
            raise _Abort("budget", f"tool-call budget exceeded ({self.lim.max_calls} calls)")
        args = self.to_json(kwargs, f"arguments of {name}")
        try:
            real, args = self.host.validate(name, args, False)
        except ValueError as exc:
            await self.flush()  # the calls before this line ran first
            self.record(name, args, None, f"rejected before running: {exc}", ran=False)
            raise _Raised("ToolFailed", {"tool": name, "error": f"rejected before running: {exc}", "args": args}) from None
        if self.host.guard is not None:
            try:
                replaced = self.host.guard(real, args)
            except Exception as exc:  # noqa: BLE001 - harness refusal ends the script
                raise _Abort("refused", f"{real}: refused by the harness: {exc}") from None
            if isinstance(replaced, dict):
                args = replaced
        if defer and self.host.plannable is not None and self.host.plannable(real, args):
            self.calls_run += 1
            pending = _Pending()
            self.queue.append((real, args, pending, self.line))
            return pending
        await self.flush()
        self.calls_run += 1
        result: Any = None
        try:
            # A private plain-JSON copy: the script may mutate what it got without touching server-side objects.
            result = _private_result(await self.host.call(real, args))
            if paused(result):
                self.calls_run -= 1
                raise _Abort("deferred", f"{real}: {result['error']}")
            failed = failure_of(result)
        except _Abort:
            raise
        except Exception as exc:  # noqa: BLE001 - a tool error is a failed call the script may handle
            failed = str(exc) or type(exc).__name__
        self.record(real, args, result, failed, ran=True)
        if self.host.progress is not None:
            await self.host.progress(self.calls_run, f"{real} ({self.calls_run} calls)")
        self.check_time()
        if failed:
            info: dict[str, Any] = {"tool": real, "args": args, "error": failed}
            if result is not None:
                info["result"] = result
            raise _Raised("ToolFailed", info)
        return result

    async def force(self, p: _Pending) -> Any:
        if not p.done:
            await self.flush()
        if p.failed is not None:  # pragma: no cover - flush raised for it already
            raise _Raised("ToolFailed", {"error": p.failed})
        return p.value

    async def flush(self) -> None:
        """Send the deferred calls as one set (host.plan); record each in order; the first failure stops here at its
        own line, the calls after it are reported as not run."""
        if not self.queue:
            return
        queue, self.queue = self.queue, []
        self.flushes += 1
        outcomes = await dispatch_plan(self.host.plan, [(n, a) for n, a, _, _ in queue])
        first: dict[str, Any] | None = None
        skipped = 0
        held = None
        fail_line = self.line
        here = self.line
        for (name, args, pending, line), (result, failed, ran) in zip(queue, outcomes):
            if result is not None:
                result = _private_result(result)
                if ran:
                    failed = failed or failure_of(result)
            pending.done, pending.value, pending.failed = True, result, failed
            self.line = line
            if not ran:
                if plan_not_submitted(result) and first is None:
                    failed = failed or failure_of(result)
                    self.record(name, args, result, failed, ran=False)
                    first, fail_line = {"tool": name, "args": args, "error": failed, "result": result}, line
                if paused(result) and held is None:
                    held = (line, f"{name}: {result['error']}")
                # queued after the failing call: in program order the script had stopped before it
                self.calls_run -= 1
                skipped += 1
                continue
            self.record(name, args, result, failed, ran=ran)
            if failed and first is None:
                first, fail_line = {"tool": name, "args": args, "error": failed}, line
                if result is not None:
                    first["result"] = result
        self.line = here
        if self.host.progress is not None:
            await self.host.progress(self.calls_run, f"{len(queue)} calls sent as one set ({self.calls_run} calls)")
        if held is not None and first is None:
            self.line = held[0]
            raise _Abort("deferred", held[1])
        await self.resolve_prints()
        if first is not None:
            self.line = fail_line
            uncertain = [{"line": ln, "tool": n} for n, _, p, ln in queue if plan_unknown(p.value)]
            if uncertain:
                first["uncertain_plan"] = uncertain
            if skipped:
                first["queued_calls_not_run"] = skipped
            raise _Raised("ToolFailed", first)

    async def defer_print(self, node: ast.Call, env: _Env) -> bool:
        """print(...) of a deferred result: keep its place in the output, render it when the result is known."""
        if not (isinstance(node.func, ast.Name) and node.func.id == "print" and env.find("print") is None):
            return False
        names = {n.id for a in [*node.args, *(k.value for k in node.keywords)] for n in ast.walk(a)
                 if isinstance(n, ast.Name)}
        snap = _Env(env)
        waiting = False
        for n in names:
            holder = env.find(n)
            if holder is None:
                continue
            v = holder.vars[n]
            if isinstance(v, (_Func, _Tool)):
                return False
            snap.vars[n] = v
            waiting = waiting or (isinstance(v, _Pending) and not v.done)
        calls_ok = all(not isinstance(c.func, ast.Name) or c.func.id in BUILTIN_NAMES
                       for a in [*node.args, *(k.value for k in node.keywords)] for c in ast.walk(a) if isinstance(c, ast.Call))
        if not waiting or not calls_ok:
            return False
        token = f"\x00print#{len(self.deferred_prints)}#{id(node)}"
        self.printed.append(token)
        self.deferred_prints.append((token, node, snap))
        return True

    async def resolve_prints(self) -> None:
        prints, self.deferred_prints = self.deferred_prints, []
        for token, node, snap in prints:
            pos = self.printed.index(token) if token in self.printed else -1
            if pos < 0:
                continue
            ready = all(not isinstance(v, _Pending) or (v.done and v.failed is None) for v in snap.vars.values())
            if not ready:
                if any(isinstance(v, _Pending) and not v.done for v in snap.vars.values()):
                    self.deferred_prints.append((token, node, snap))  # still waiting for a later set
                else:
                    del self.printed[pos]  # its call failed: the script stopped before this print in Python order
                continue
            del self.printed[pos]
            tail = self.printed[pos:]
            del self.printed[pos:]
            try:
                await self.call(node, snap)
            except _Raised as exc:
                self.printed.append(f"(print failed: {exc.info.get('error')})")
            self.printed.extend(tail)

    def record(self, name: str, args: dict[str, Any], result: Any, failed: str | None, ran: bool) -> None:
        write = self.host.is_write_call(name, args) if self.host.is_write_call else self.host.is_write(name)
        action = args.get("action") if isinstance(args, dict) else None
        label = f"{name}:{action}" if isinstance(action, str) else name
        facts = {k: result[k] for k in LOG_FACTS if isinstance(result, dict) and k in result
                 and isinstance(result[k], (str, int, float, bool)) and k != "error"}
        entry: dict[str, Any] = {"line": self.line, "tool": label, "ok": 0 if failed else 1}
        if write:
            entry["write"] = True
            if failed and ran:
                risk = receipt(result)
                self.receipts.include(risk)
                facts.update(risk.flags())
                if isinstance(result, dict):
                    facts.update({k: result[k] for k in ("request_id", "receipt_id", "retain_request_id",
                                  "failed_outcome", "failed_batch_outcome", "stage_outcome")
                                  if isinstance(result.get(k), (str, int))})
                    if isinstance(issue := result.get("kontakt_failure"), dict):
                        facts["kontakt_failure"] = issue
        if facts:
            entry["facts"] = facts
        if failed:
            self.calls_failed += 1
            entry["error"] = failed[:300]
            if not ran:
                entry["not_run"] = True
        elif write:
            self.writes_ok += 1
        prev = self.log[-1] if self.log else None
        if prev is not None and not failed and "error" not in prev and all(
                prev.get(k) == entry.get(k) for k in ("line", "tool", "write", "facts")):
            prev["ok"] += 1
            return
        self.log.append(entry)


def _matches(handler: ast.ExceptHandler, exc: _Raised) -> bool:
    if handler.type is None:
        return True
    names = [handler.type] if isinstance(handler.type, ast.Name) else list(handler.type.elts)  # type: ignore[union-attr]
    for n in names:
        nid = n.id  # type: ignore[union-attr]
        if nid == "Exception" or nid == exc.kind or _PARENTS.get(exc.kind) == nid:
            return True
    return False


def _truth(v: Any) -> bool:
    if isinstance(v, (_Func, _Builtin, _Tool, _Method, _Math)):
        return True
    return bool(v)


def _isint(v: Any) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def _bad(msg: str) -> Any:
    raise _Raised("TypeError", {"error": msg})


def _numbers(spec: str) -> list[str]:
    out, cur = [], ""
    for ch in spec:
        if ch.isdigit():
            cur += ch
        elif cur:
            out.append(cur)
            cur = ""
    if cur:
        out.append(cur)
    return out


def _kind(v: Any) -> str:
    if isinstance(v, _Func):
        return "function"
    if isinstance(v, _Builtin) and v.name in _TYPE_CLASSES:
        return f"class '{v.name}'"
    if isinstance(v, (_Builtin, _Method)):
        return "builtin function"
    if isinstance(v, _Tool):
        return "tool function"
    if isinstance(v, _Math):
        return "module"
    if isinstance(v, slice):
        return "slice"
    return type(v).__name__ if isinstance(v, _VALUE_TYPES) else "object"


def _methods_for(obj: Any) -> set[str] | None:
    t = type(obj)
    return {str: _STR_METHODS, list: _LIST_METHODS, dict: _DICT_METHODS, set: _SET_METHODS,
            tuple: _TUPLE_METHODS}.get(t)


_BINOPS: dict[type, Callable[[Any, Any], Any]] = {
    ast.Add: lambda a, b: a + b, ast.Sub: lambda a, b: a - b, ast.Mult: lambda a, b: a * b,
    ast.Div: lambda a, b: a / b, ast.FloorDiv: lambda a, b: a // b, ast.Mod: lambda a, b: a % b,
    ast.Pow: lambda a, b: a ** b, ast.BitAnd: lambda a, b: a & b, ast.BitOr: lambda a, b: a | b,
    ast.BitXor: lambda a, b: a ^ b, ast.LShift: lambda a, b: a << b, ast.RShift: lambda a, b: a >> b,
}
_CMPOPS: dict[type, Callable[[Any, Any], Any]] = {
    ast.Eq: lambda a, b: a == b, ast.NotEq: lambda a, b: a != b, ast.Lt: lambda a, b: a < b,
    ast.LtE: lambda a, b: a <= b, ast.Gt: lambda a, b: a > b, ast.GtE: lambda a, b: a >= b,
}


# --------------------------------------------------------------------------------------------- entry point

async def run(code: str, host: Host, limits: Limits = Limits()) -> dict[str, Any]:
    """Check, then run. Raises ScriptInvalid when nothing ran; otherwise always returns the report."""
    tree = check(code, host, limits)
    it = _Interp(host, limits)
    value: Any = None
    stop: dict[str, Any] | None = None
    status = "completed"
    env = _Env()
    try:
        try:
            body = tree.body
            for i, s in enumerate(body):
                if i == len(body) - 1 and isinstance(s, ast.Expr):
                    it.tick(s)
                    value = await it.expr(s.value, env)
                else:
                    await it.stmt(s, env)
        except _Return as r:
            value = r.value
        await it.flush()
    except (_Break, _Continue):
        stop = {"type": "SyntaxError", "error": "break/continue outside a loop", "line": it.line}
    except _Raised as exc:
        stop = {**exc.info, "line": it.line}
    except _Abort as exc:
        stop = {"type": exc.kind, "error": exc.message, "line": it.line}
    except RecursionError:
        stop = {"type": "budget", "error": "script nested too deeply", "line": it.line}
    except MemoryError:
        stop = {"type": "budget", "error": "out of memory", "line": it.line}
    except Exception as exc:  # noqa: BLE001 - an interpreter fault must still report the calls that ran
        stop = {"type": "InternalError", "error": f"{type(exc).__name__}: {exc}"[:500], "line": it.line}
    if it.queue:
        # the script stopped for another reason after deferred calls: they come first in program order, so they run
        # (a failure among them is the real stop)
        try:
            await it.flush()
        except _Raised as exc:
            stop = {**exc.info, "line": it.line}
        except _Abort as exc:
            stop = {"type": exc.kind, "error": exc.message, "line": it.line}
    for token, _, _ in it.deferred_prints:
        if token in it.printed:
            it.printed.remove(token)
    # Same top-level vocabulary as batch steps ('completed' / 'incomplete'), so clients and harnesses that look for
    # failed statuses see a script that did not finish as failed.
    if stop is not None:
        status = "incomplete"
    elif it.calls_failed:
        status = "completed_with_handled_failures"
    out: dict[str, Any] = {"status": status, "calls_run": it.calls_run, "writes_ok": it.writes_ok,
                           "calls_failed": it.calls_failed}
    if stop is not None:
        out["stop_reason"] = {"ToolFailed": "tool_failed", "budget": "budget", "deferred": "deferred",
                              "refused": "refused_by_harness"}.get(stop["type"], "script_error")
    if stop is None and value is not None:
        try:
            rendered = it.to_json(value, "result")
            text_len = len(it.render(rendered, limits.max_output_chars + 1))
            out["result"] = rendered
        except _Raised as exc:
            text_len = limits.max_output_chars + 1
            out["result_error"] = exc.info["error"]
        except MemoryError:
            # Keep the call log and never try to build a still larger preview.
            text_len = 0
            out.update(result_truncated=True, result_error="MemoryError")
        except (_Abort, RecursionError):
            text_len = limits.max_output_chars + 1
        if text_len > limits.max_output_chars:
            out.pop("result", None)
            try:
                preview = it.render(value, 10 ** 9)[: limits.max_output_chars // 2]
            except (_Raised, _Abort, RecursionError, MemoryError):
                preview = ""
            out["result_truncated"] = True
            out["result_preview"] = preview
    if it.printed:
        out["printed"] = it.printed
    out["calls"] = it.log
    if stop is not None:
        out["stopped_at_line"] = stop.pop("line")
        out["error"] = stop
        failed_tool = stop.get("type") == "ToolFailed"
        if it.writes_ok:
            out["note"] = (f"{it.writes_ok} write call(s) completed before the stop and were NOT rolled back; "
                           "the script did not finish" + (" (error.result is the failed call's full answer)."
                                                          if failed_tool else "."))
        else:
            out["note"] = "No successful earlier write is recorded. Check the failed step for any effects."
    if stop is not None:
        out["resume"] = _resume_report(tree, host, it.log, out["stopped_at_line"], stop)
        if stop.get("uncertain_plan"):
            out.update(result_unknown=True, note=out["resume"]["how_to_resume"])
    if it.receipts.no_retry:
        out.update(it.receipts.flags(), note=it.receipts.advice())
        if "resume" in out:
            out["resume"]["how_to_resume"] = out["note"]
    if it.handled:
        out["handled_failures"] = it.handled
    out["elapsed_seconds"] = round(time.monotonic() - it.t0, 3)
    return out


def _resume_report(tree: ast.AST, host: Host, log: list[dict[str, Any]], line: int, stop: dict[str, Any]) -> dict:
    """Deploy 29 (blind g1: "show which writes were verified, which never ran, which are unknown").

    written: write calls that returned success (their own read-back passed); failed_call: the call that stopped the
    script and whether it wrote; not_reached: tool calls written after the stop line (loop iterations that did not
    run are not listed); unknown: writes whose effect is not known."""
    written = [{"line": e["line"], "tool": e["tool"], "calls": e["ok"], **({"status": e["facts"].get("status")}
               if isinstance(e.get("facts"), dict) and e["facts"].get("status") else {})}
               for e in log if e.get("write") and e.get("ok") and not e.get("error")]
    rep: dict[str, Any] = {"stopped_at_line": line, "written_ok": written}
    unknown: list[dict[str, Any]] = []
    if stop.get("type") == "ToolFailed":
        err = str(stop.get("error") or "")
        result = stop.get("result")
        status = result.get("status") if isinstance(result, dict) else None
        nothing = (plan_not_submitted(result) or "rejected before running" in err
                   or "Nothing was written" in err or "Nothing was run" in err
                   or "[no Cubase write was made by this call]" in err
                   or (isinstance(result, dict) and (result.get("written") is False or result.get("nothing_ran") is True)))
        risk = receipt(result)
        effect = ("receipt pending" if risk.pending else "unknown" if risk.unknown else
                  "partial" if risk.partial else "nothing written" if nothing else
                  f"the tool answered status={status!r}: read error.result for what it did" if status else "unknown")
        rep["failed_call"] = {"line": line, "tool": stop.get("tool"), "effect": effect}
        name = str(stop.get("tool") or "")
        write = host.is_write_call(name, stop.get("args") or {}) if host.is_write_call else host.is_write(name)
        if isinstance(result, dict) and isinstance(result.get("kontakt_failure"), dict):
            rep["failed_call"]["kontakt_failure"] = result["kontakt_failure"]
        if effect == "unknown" and write and "kontakt_failure" not in rep["failed_call"]:
            unknown.append({"line": line, "tool": name})
    # Include earlier failures even if the script caught ToolFailed before stopping elsewhere.
    for entry in log:
        if not entry.get("write") or not entry.get("error") or entry.get("not_run"):
            continue
        facts = entry.get("facts", {})
        location = {"line": entry["line"], "tool": entry["tool"].partition(":")[0]}
        if facts.get("result_unknown"):
            issue = facts.get("kontakt_failure", {})
            stage = issue.get("unknown_stage") or issue
            record = {**location, **{k: stage[k] for k in
                      ("request_id", "receipt_id", "retain_request_id", "editor_receipt", "path", "track", "slot")
                      if k in stage}}
            if record not in unknown:
                unknown.append(record)
        if facts.get("receipt_pending"):
            # A routing request can own a different receipt from the initial instrument load.
            pending = facts.get("kontakt_failure") or facts
            rep.setdefault("pending", []).append({**location, **{k: pending[k] for k in
                    ("request_id", "receipt_id", "retain_request_id", "editor_receipt", "path", "track", "slot")
                    if k in pending}})
    rep["unknown"] = unknown
    # An explicit finally may have run after the original failure, including a cleanup write.
    reached = {(e["line"], e["tool"].partition(":")[0]) for e in log}
    later = sorted({(n.lineno, n.func.id) for n in ast.walk(tree)
                    if isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and n.func.id in host.names
                    and n.lineno > line} - reached)
    modal = isinstance(stop.get("result"), dict) and stop["result"].get("reason") == "modal_dialog_open"
    if stop.get("uncertain_plan") or (modal and stop["result"].get("result_unknown")):
        for item in stop.get("uncertain_plan") or [{"line": line, "tool": stop.get("tool")}]:
            if item not in rep["unknown"]:
                rep["unknown"].append(item)
        if "failed_call" in rep and {"line": line, "tool": stop.get("tool")} in rep["unknown"]:
            rep["failed_call"]["effect"] = "unknown"
        later = set(later) - {(item["line"], item["tool"]) for item in rep["unknown"]}
        rep["not_reached"] = [{"line": ln, "tool": name} for ln, name in sorted(later)]
        rep["how_to_resume"] = ("Wait for the user, then read back every uncertain target. Do not replay this group."
                                if modal
                                else "Read back every uncertain target. Do not replay this group.")
        return rep
    rep["not_reached"] = [{"line": ln, "tool": name} for ln, name in later]
    rep["how_to_resume"] = ("Read back every uncertain target. Do not replay the failed call or batch."
                             if unknown else
                             "Keep completed work. Check the failed call and not_reached list before continuing. "
                             "A loop may have completed earlier iterations.")
    return rep
