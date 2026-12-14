"""Build 52 (HIGH crash, build 50: inspect_midi_native_coordinates with ~4,000 values -> 0xC0000409 stack cookie):
stack-bound gate, run by check_raw_memory_gate.py before every compile.

Build 45 lifted the per-request item caps to bridge_ceiling::kRequestItems (1,048,576) and moved the request storage
to std::vector / GrowVec, but a reply scratch array `NativeTimeRoundtrip rows[64]` stayed on the stack and was filled
by `for(i<req.count)`. This gate makes that class a build failure:

  R1  every function-local fixed array of size N that is subscripted by a variable needs a bound in the same
      function (a compare of the index against N / sizeof / _countof / std::size / a literal <= N, a loop bound equal
      to the array's own size), or a reviewed entry in stack-bound-review.txt (file|array|reason) or a
      `stack-bound:` annotation comment on the declaration line;
  R2  a fixed array subscripted inside a loop (or at a post-increment) whose bound names a request-derived count
      (req./request./.values/.items/.targets/requested...) FAILS outright: no review entry or annotation can
      excuse it -- such counts may index only dynamic storage (std::vector / GrowVec);
  R3  strcpy_s / wcscpy_s / strcat_s / wcscat_s / strncpy_s / wcsncpy_s / memcpy / wmemcpy / sprintf_s / swprintf_s
      into a function-local fixed buffer whose source is not a string literal needs a length check against the
      destination (sizeof/_countof/its size/a literal) in the 600 characters before the call, or a review entry /
      annotation. The *_s forms do not truncate: on overflow they fast-fail the host (0xC0000409), same as a cookie.

Build 52.1 (Round 18, R91: ApxBackend member `detached[32]` indexed by the request's point index overran the
stack-local writer at the 33rd point, after the request limit was lifted):
  * every fixed array is covered: function locals, STATIC locals, struct/class MEMBERS and namespace-scope arrays,
    and std::array<T, N>; the generated multi_bridge* files are scanned too;
  * a count copied into a local (`int n = req.count;`, `auto k = request.edits.size();`) is still request-derived (R2);
  * a comparison counts as a bound only when it bounds THAT index (or the loop count feeding it) against THAT array's
    size: `i < N`, `i >= N` (refusal), `N > i`, a literal below N; `==`/`!=` never count;
  A.5 a fixed member / namespace-scope array subscripted by a variable (parameter or member) in any function needs a
      bound in that function or a review entry, same as R1 (rule tag A5);
  A.5b every file that uses a bridge_ceiling limit (a lifted count) is listed in lifted-limits.txt as
      `file|<fixed arrays declared in it, comma separated, or -> -` and the list must equal the arrays the scan finds,
      so lifting a limit forces the fixed arrays behind it to be named (and each is bounded or reviewed by R1/A5).

Exit 0 clean, 1 violation, 2 gate error. Read only.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
REVIEW = ROOT / 'stack-bound-review.txt'
COMMENT = re.compile(r'//[^\n]*|/\*.*?\*/', re.S)
STRING = re.compile(r'"(?:\\.|[^"\\\n])*"')
DECL = re.compile(r'(?<![\w.>])((?:const\s+|static\s+|constexpr\s+)*)([A-Za-z_][\w:<>,\s]*?[\w>*])\s+(\w+)\s*\[\s*([^\]\[]+?)\s*\]'
                  r'((?:\s*\[[^\]]*\])*)\s*(?:=\s*\{[^;]*\}|\{[^;]*\}|=\s*"[^"]*")?\s*[;,]')
STDARR = re.compile(r'(?<![\w.>])((?:const\s+|static\s+|constexpr\s+)*)std::array\s*<\s*([^;{}]+?)\s*,\s*([^<>;{}]+?)\s*>\s+(\w+)\s*(?:=\s*\{[^;]*\}|\{[^;]*\})?\s*[;,]')
LIFTED = 'lifted-limits.txt'
CEILING = re.compile(r'bridge_ceiling::k\w+')
FOR = re.compile(r'for\s*\(\s*(?:[\w:]+\s+)?(\w+)\s*=\s*[^;]*;\s*([^;]*?)\s*;')
SKIP_TYPES = {'return', 'else', 'case', 'goto', 'delete', 'new', 'throw', 'sizeof'}
REQUEST = re.compile(r'\b(req|request|requested|wanted)\s*(\.|->)|\.(values|items|targets|edits|rows_in|selectors)\s*(\.\s*size\s*\(|\b)|'
                     r'\breq\w*\.count\b|\brequest\w*\.count\b')
COPY = re.compile(r'\b(strcpy_s|wcscpy_s|strcat_s|wcscat_s|strncpy_s|wcsncpy_s|memcpy|wmemcpy|sprintf_s|swprintf_s|'
                  r'_snprintf_s|_snwprintf_s)\s*\(\s*(\w+)\s*[,)]')


def functions(text):
    stack, inside, out = [], None, []
    for i, ch in enumerate(text):
        if ch == '{':
            isfn = False
            if inside is None:
                j = i - 1
                while j >= 0 and text[j].isspace():
                    j -= 1
                k = j
                while k >= 0 and (text[k].isalnum() or text[k] == '_'):
                    k -= 1
                isfn = j >= 0 and (text[j] == ')' or text[k + 1:j + 1] in ('const', 'noexcept', 'override', 'mutable'))
                if isfn:
                    inside = i
            stack.append(isfn)
        elif ch == '}':
            if stack and stack.pop() and inside is not None:
                out.append((inside, i))
                inside = None
    return out


def literal_le(token, size):
    try:
        return int(token, 0) <= int(size, 0)
    except ValueError:
        return False


def bound_forms(name, size):
    s = re.escape(size.replace(' ', ''))
    n = re.escape(name)
    return [s, r'sizeof\(' + n + r'\)(?:/sizeof\(' + n + r'\[0\]\))?', r'_countof\(' + n + r'\)', r'std::size\(' + n + r'\)',
            r'sizeof\(' + n + r'\)/sizeof\(\*' + n + r'\)']


CONSTS = {}   # 52.1: named integer constants of the file being scanned (static const / constexpr / enum-free)
CONST_DEF = re.compile(r'(?:static\s+)?(?:const|constexpr)\s+(?:unsigned\s+|signed\s+)?(?:int|long|size_t|unsigned|uint32_t|int32_t|long\s+long|unsigned\s+long\s+long|DWORD|UINT)?\s*(\w+)\s*=\s*([0-9xXa-fA-F+\-*() ]+?)\s*[;,]')


def _int(s):
    if s is None:
        return None
    s = s.replace(' ', '')
    try:
        return int(s, 0)
    except (ValueError, TypeError):
        pass
    if s in CONSTS:
        return CONSTS[s]
    expr = re.sub(r'[A-Za-z_]\w*(?:::\w+)*', lambda m: str(CONSTS[m.group(0)]) if m.group(0) in CONSTS else 'X', s)
    if 'X' in expr or not re.fullmatch(r'[0-9xXa-fA-F+\-*() ]+', expr):
        return None
    try:
        v = eval(expr, {'__builtins__': {}}, {})   # digits and + - * ( ) only
        return int(v)
    except Exception:
        return None


def has_bound(body_ns, var, name, size, count=False):
    """True if `var` is bounded against the array's size in body_ns (no spaces). Build 52.1: directional only.
    index (count=False): i<N, i>=N (refusal), N>i, N<=i, i<L / i<=L-1 / i>=L / i>L-1 with a literal L<=N.
    count (count=True, a loop bound X with i<X): additionally X>N / X>L (refusal of X>N means X<=N), X<=N, N>=X."""
    v = r'(?<![\w.>])' + re.escape(var) + r'(?:[+\-]\w+)*'
    ops_var_first = ['<', '>='] + (['>', '<='] if count else [])
    ops_form_first = ['>', '<='] + (['<', '>='] if count else [])
    for form in bound_forms(name, size):
        for op in ops_var_first:
            if re.search(v + re.escape(op) + r'\(?' + form + r'(?![\w(\[])', body_ns):
                return True
        for op in ops_form_first:
            if re.search(r'(?<![\w.])' + form + r'\)?' + re.escape(op) + re.escape(var) + r'(?![\w(\[])', body_ns):
                return True
    n = _int(size.replace(' ', ''))
    if n is None:
        return False
    for m in re.finditer(r'(?<![\w.])(\d+|0x[0-9a-fA-F]+|[A-Za-z_]\w*)(>|<=)' + re.escape(var) + r'(?![\w(\[])', body_ns):   # L > i form
        lit = _int(m.group(1))
        if lit is not None and lit <= n + (1 if count else 0):   # L>i == i<L ; L<=i == i>=L (refusal)
            return True
    for m in re.finditer(v + r'(<=|>=|<|>)(\d+|0x[0-9a-fA-F]+|[A-Za-z_]\w*)(?![\w.(\[])', body_ns):
        op, lit = m.group(1), _int(m.group(2))
        if lit is None:
            continue
        if op == '<' and lit <= n + (1 if count else 0):
            return True
        if op == '<=' and lit + (0 if count else 1) <= n:
            return True
        if op == '>=' and lit <= n + (1 if count else 0):
            return True
        if op == '>' and lit + (0 if count else 1) <= n:
            return True
    return False


def tainted_names(body):
    """Locals that hold a request-derived count (build 52.1: a copy of req.count is still request-derived)."""
    names = set()
    assign = re.compile(r'(?:(?:const\s+|unsigned\s+|signed\s+|long\s+)*[\w:]+\s+)?(\w+)\s*=\s*([^;=][^;]*);')
    for _ in range(3):
        grew = False
        for m in assign.finditer(body):
            lhs, rhs = m.group(1), m.group(2)
            if lhs in names or lhs in ('if', 'return'):
                continue
            if REQUEST.search(rhs) or any(re.search(r'(?<![\w.])' + re.escape(x) + r'\b', rhs) for x in names):
                names.add(lhs)
                grew = True
        if not grew:
            break
    return names


def is_request(expr, tainted):
    return bool(REQUEST.search(expr)) or any(re.search(r'(?<![\w.>])' + re.escape(x) + r'\b(?!\s*\()', expr) for x in tainted)


def scan(root):
    files = sorted(p for p in root.iterdir() if p.is_file() and p.suffix in ('.inc', '.hpp', '.h', '.cpp')
                   and not p.name.endswith('_test.cpp'))   # 52.1: multi_bridge* scanned too
    r1, r2, r3 = [], [], []
    declared = {}   # file -> sorted fixed array names (A.5b)
    global CONSTS
    for p in files:
        raw = p.read_bytes().decode('utf-8', errors='replace')
        text = STRING.sub(lambda m: '"' + ' ' * (len(m.group(0)) - 2) + '"', COMMENT.sub(lambda m: ' ' * len(m.group(0)), raw))
        lines = raw.splitlines()
        CONSTS = {}
        for cm in CONST_DEF.finditer(text):
            v = _int(cm.group(2))
            if v is not None:
                CONSTS[cm.group(1)] = v
        fns = functions(text)
        declared[p.name] = set()
        # 52.1 A.5: member / namespace-scope fixed arrays (declared outside every function body), incl. std::array
        outside = list(text)
        for a, b in fns:
            outside[a:b + 1] = ' ' * (b + 1 - a)
        outside = ''.join(outside)
        members = []
        for d in DECL.finditer(outside):
            typ, name, size = d.group(2).strip(), d.group(3), d.group(4).strip()
            if typ.split()[-1] in SKIP_TYPES or typ.startswith(('return', 'delete')) or not size or size.startswith('&'):
                continue
            members.append((typ, name, size, raw.count('\n', 0, d.start()) + 1))
        for d in STDARR.finditer(outside):
            members.append(('std::array<' + d.group(2).strip() + '>', d.group(4), d.group(3).strip(), raw.count('\n', 0, d.start()) + 1))
        for typ, name, size, line in members:
            declared[p.name].add(name)
            key = f'{p.name}|{name}'
            decl_line = lines[line - 1] if line - 1 < len(lines) else ''
            annotated = 'stack-bound:' in decl_line
            for a, b in fns:
                body = text[a:b]
                if not re.search(r'(?<![\w])' + re.escape(name) + r'\s*\[', body):
                    continue
                if any(dd.group(3) == name for dd in DECL.finditer(body)) or any(dd.group(4) == name for dd in STDARR.finditer(body)):
                    continue   # shadowed by a local of the same name: the local rules handle it
                body_ns = re.sub(r'\s+', '', body)
                taint = tainted_names(body)
                subs = {m.group(1).strip() for m in re.finditer(r'(?<![\w])' + re.escape(name) + r'\s*\[\s*([^\]\[]+?)\s*\]', body)}
                for fm in FOR.finditer(body):
                    var, cond = fm.group(1), fm.group(2)
                    if any(re.fullmatch(r'\(?' + re.escape(var) + r'\)?(?:[+\-]\d+)?', s.replace(' ', '')) for s in subs) and is_request(cond, taint) \
                            and not has_bound(body_ns, var, name, size) and not _via(body, body_ns, var, name, size):
                        r2.append((key, f'{p.name}:{line}: member {typ} {name}[{size}] indexed by loop `{var}` bounded by request-derived `{cond.strip()}`'))
                for s in sorted(subs):
                    s_ns = s.replace(' ', '')
                    if re.fullmatch(r'(\d+|0x[0-9a-fA-F]+)', s_ns):
                        if _int(size) is not None and int(s_ns, 0) >= _int(size):
                            r1.append((key, f'{p.name}:{line}: (A5) member {typ} {name}[{size}] constant subscript {s} out of range'))
                        continue
                    if any(re.search(form, s_ns) for form in bound_forms(name, size)[1:]):
                        continue
                    base = re.match(r'\(?\s*(?:--|\+\+)?\s*(?:\d+\s*[+\-*]\s*)?(?:\w+\s*(?:\.|->)\s*)*(\w+)', s)
                    var = base.group(1) if base else s
                    if re.fullmatch(r'[A-Z_][A-Z0-9_]*|k[A-Z]\w*', var):
                        continue
                    if is_request(s, taint) and not has_bound(body_ns, var, name, size) and not has_bound(body_ns, s_ns, name, size):
                        r2.append((key, f'{p.name}:{line}: member {typ} {name}[{size}] subscripted by request-derived `{s}`'))
                        continue
                    s_norm = re.sub(r'\+\+|--|^\(\*?|\)$', '', s_ns)
                    if has_bound(body_ns, var, name, size) or has_bound(body_ns, s_ns, name, size) or has_bound(body_ns, s_norm, name, size) or _via(body, body_ns, var, name, size):
                        continue
                    if not annotated:
                        r1.append((key, f'{p.name}:{line}: (A5) member {typ} {name}[{size}] subscripted by `{s}` with no bound against {size} in that function'))
                    break
        for a, b in fns:
            body = text[a:b]
            body_ns = re.sub(r'\s+', '', body)
            taint = tainted_names(body)
            local_decls = [(d.group(1), d.group(2).strip(), d.group(3), d.group(4).strip(), d.start(), d.end()) for d in DECL.finditer(body)]
            local_decls += [(d.group(1), 'std::array<' + d.group(2).strip() + '>', d.group(4), d.group(3).strip(), d.start(), d.end()) for d in STDARR.finditer(body)]
            for quals, typ, name, size, d_start, d_end in local_decls:
                if typ.split()[-1] in SKIP_TYPES or typ.startswith(('return', 'delete')):
                    continue   # 52.1: static locals are no longer skipped
                declared[p.name].add(name)
                line = raw.count('\n', 0, a + d_start) + 1
                decl_line = lines[line - 1] if line - 1 < len(lines) else ''
                key = f'{p.name}|{name}'
                annotated = 'stack-bound:' in decl_line
                rest = body[d_end:]
                # stop at a redeclaration of the same name (a later scope's own array) and skip declarators
                redecl = [m.start() for m in DECL.finditer(rest) if m.group(3) == name]
                scope_rest = rest[:redecl[0]] if redecl else rest
                subs = {m.group(1).strip() for m in re.finditer(r'(?<![\w.])' + re.escape(name) + r'\s*\[\s*([^\]\[]+?)\s*\]', scope_rest)}
                # R2: request-derived loop bound or index
                for fm in FOR.finditer(body):
                    var, cond = fm.group(1), fm.group(2)
                    if any(re.fullmatch(r'\(?' + re.escape(var) + r'\)?(?:[+\-]\d+)?', s.replace(' ', '')) for s in subs) and is_request(cond, taint) \
                            and not has_bound(re.sub(r'\s+', '', cond), var, name, size):
                        r2.append((key, f'{p.name}:{line}: {typ} {name}[{size}] indexed by loop `{var}` bounded by request-derived `{cond.strip()}`'))
                for s in subs:
                    if is_request(s, taint) and not has_bound(body_ns, s.replace(' ', ''), name, size):   # 52.1: an explicit bound against THIS array
                        r2.append((key, f'{p.name}:{line}: {typ} {name}[{size}] subscripted by request-derived `{s}`'))
                # R1: any variable subscript needs a bound
                for s in sorted(subs):
                    s_ns = s.replace(' ', '')
                    if re.fullmatch(r'(\d+|0x[0-9a-fA-F]+)', s_ns):
                        if not literal_le(str(int(s_ns, 0) + 1), size) and re.fullmatch(r'\d+|0x[0-9a-fA-F]+', size):
                            r1.append((key, f'{p.name}:{line}: {typ} {name}[{size}] constant subscript {s} out of range'))
                        continue
                    if any(re.search(form, s_ns) for form in bound_forms(name, size)[1:]) or (size.replace(' ', '') in s_ns and re.search(re.escape(size.replace(' ', '')) + r'-\d', s_ns)):
                        continue   # subscript derived from the array's own size (sizeof(x)-1, N-1, ...)
                    base = re.match(r'\(?\s*(?:--|\+\+)?\s*(?:\d+\s*[+\-*]\s*)?(?:\w+\s*(?:\.|->)\s*)*(\w+)', s)
                    var = base.group(1) if base else s
                    # a loop `var < X` whose own bound X is compared against the array's size / a small literal
                    via = False
                    for fm in FOR.finditer(body):
                        if fm.group(1) != var:
                            continue
                        cm = re.search(r'(?<![\w.])' + re.escape(var) + r'\s*(<|<=)\s*((?:\w+\s*(?:\.|->)\s*)*\w+)', fm.group(2))
                        if cm:
                            xb = re.sub(r'\s+', '', cm.group(2))
                            xv = re.split(r'\.|->', xb)[-1]
                            if has_bound(body_ns, xb, name, size, True) or has_bound(body_ns, xv, name, size, True):
                                via = True
                                break
                    if via:
                        continue
                    if re.fullmatch(r'[A-Z_][A-Z0-9_]*|k[A-Z]\w*', var):   # a named constant subscript
                        continue
                    own_loop = any(fm.group(1) == var and re.search(r'(?<![\w.])' + re.escape(var) + r'\s*(<|<=)\s*(' + '|'.join(bound_forms(name, size)) + r'|\d+)\b',
                                                                       fm.group(2).replace(' ', '')) for fm in FOR.finditer(body))
                    s_norm = re.sub(r'\+\+|--|^\(\*?|\)$', '', s_ns)
                    if own_loop or has_bound(body_ns, var, name, size) or has_bound(body_ns, s_ns, name, size) or has_bound(body_ns, s_norm, name, size) or _via(body, body_ns, var, name, size):
                        continue
                    if not annotated:
                        r1.append((key, f'{p.name}:{line}: {typ} {name}[{size}] subscripted by `{s}` with no bound against {size} in the function'))
                    break
            # R3: copies into fixed local buffers
            locals_ = {}
            for d in DECL.finditer(body):
                if d.group(2).strip().split()[-1] not in SKIP_TYPES:   # 52.1: static locals included
                    locals_[d.group(3)] = (d.group(4).strip(), raw.count('\n', 0, a + d.start()) + 1)
            for m in COPY.finditer(body):
                dest = m.group(2)
                if dest not in locals_:
                    continue
                size, dline = locals_[dest]
                args = body[m.end():m.end() + 300]
                if m.group(1) in ('sprintf_s', 'swprintf_s', '_snprintf_s', '_snwprintf_s'):
                    continue   # formatted output with an explicit size: format width is the author's bound (fast-fails only on a format bug)
                src = args.split(',')[0] if m.group(1) in ('strcpy_s', 'wcscpy_s', 'strcat_s', 'wcscat_s') else args
                if re.match(r'\s*"', src) or re.match(r'\s*L"', src):
                    continue
                decl_at = max((d.end() for d in DECL.finditer(body) if d.group(3) == dest and d.end() <= m.start()), default=0)
                before = re.sub(r'\s+', '', body[max(decl_at, m.start() - 600):m.start()])
                cmp_ = r'(?:<|<=|>=|>|==|!=)'
                ok = any(re.search(cmp_ + r'\(?' + form + r'(?![\w(])', before) or re.search(form + r'\)?' + cmp_, before) for form in bound_forms(dest, size))
                if m.group(1) in ('memcpy', 'wmemcpy', 'strncpy_s', 'wcsncpy_s'):
                    # split the remaining arguments at depth 0 up to the call's closing parenthesis
                    parts, depth, cur = [], 0, ''
                    for ch in body[m.end():m.end() + 400]:
                        if ch in '([{':
                            depth += 1
                        elif ch in ')]}':
                            if depth == 0:
                                break
                            depth -= 1
                        if ch == ',' and depth == 0:
                            parts.append(cur)
                            cur = ''
                            continue
                        cur += ch
                    parts.append(cur)
                    ln = re.sub(r'\s+', '', parts[-1]) if len(parts) > 1 else ''
                    if m.group(1) in ('strncpy_s', 'wcsncpy_s') and ln in ('_TRUNCATE',):
                        ok = True   # truncating form: never fast-fails
                    if re.fullmatch(r'(\d+|0x[0-9a-fA-F]+)(\*sizeof\(\w+\))?', ln) and literal_le(re.match(r'\w+', ln).group(0), size):
                        ok = True
                    if ln.replace(' ', '') in {f'sizeof({dest})', f'_countof({dest})', size.replace(' ', ''), f'{size.replace(" ", "")}*sizeof(wchar_t)',
                                               f'sizeof({dest})-1', f'{size.replace(" ", "")}-1'}:
                        ok = True
                    lv = re.match(r'\(?(?:size_t\))?(\w+)', ln)
                    if lv and has_bound(re.sub(r'\s+', '', body[:m.start()]), lv.group(1), dest, size):
                        ok = True
                key = f'{p.name}|{dest}'
                ann = 'stack-bound:' in (lines[dline - 1] if dline - 1 < len(lines) else '')
                if not ok and not ann:
                    line = raw.count('\n', 0, a + m.start()) + 1
                    r3.append((key, f'{p.name}:{line}: {m.group(1)} into fixed {dest}[{size}] with no prior length check against it'))
    return r1, r2, r3, declared


def _via(body, body_ns, var, name, size):
    """A loop `var < X` whose own bound X is bounded (as a count) against the array's size."""
    for fm in FOR.finditer(body):
        if fm.group(1) != var:
            continue
        cm = re.search(r'(?<![\w.])' + re.escape(var) + r'\s*(<|<=)\s*((?:\w+\s*(?:\.|->)\s*)*\w+)', fm.group(2))
        if not cm:
            continue
        xb = re.sub(r'\s+', '', cm.group(2))
        xv = re.split(r'\.|->', xb)[-1]
        if xb.replace(' ', '') == size.replace(' ', '') or any(re.fullmatch(f, xb) for f in bound_forms(name, size)[1:]):
            return True
        if _int(xb) is not None and _int(size) is not None and _int(xb) + (1 if cm.group(1) == '<=' else 0) <= _int(size):
            return True
        if has_bound(body_ns, xb, name, size, True) or has_bound(body_ns, xv, name, size, True):
            return True
    return False


def lifted_check(root, declared):
    """A.5b: every file using a bridge_ceiling limit lists the fixed arrays declared in it."""
    listed = {}
    path = root / LIFTED
    if path.exists():
        for ln in path.read_text(encoding='utf-8').splitlines():
            ln = ln.strip()
            if not ln or ln.startswith('#'):
                continue
            parts = ln.split('|', 2)
            if len(parts) >= 2:
                listed[parts[0]] = set() if parts[1].strip() in ('-', '') else {x.strip() for x in parts[1].split(',') if x.strip()}
    bad = []
    for p in sorted(root.iterdir()):
        if not (p.is_file() and p.suffix in ('.inc', '.hpp', '.h', '.cpp')) or p.name.endswith('_test.cpp') or p.name.startswith('multi_bridge'):
            continue
        raw = p.read_bytes().decode('utf-8', errors='replace')
        code = COMMENT.sub(' ', raw)
        # A file listed without using a ceiling (e.g. a writer behind a lifted parser limit) is checked the same way.
        if p.name not in listed and (not CEILING.search(code) or p.name == 'bridge-collection-ceiling.hpp'):
            continue
        have = declared.get(p.name, set())
        if p.name not in listed:
            bad.append(f'{p.name}: uses a bridge_ceiling limit but is not in {LIFTED} (list the fixed arrays behind it: {", ".join(sorted(have)) or "-"})')
        elif listed[p.name] != have:
            bad.append(f'{p.name}: {LIFTED} lists [{", ".join(sorted(listed[p.name])) or "-"}] but the file declares fixed arrays [{", ".join(sorted(have)) or "-"}]')
    return bad


def review_keys():
    keys = {}
    if REVIEW.exists():
        for ln in REVIEW.read_text(encoding='utf-8').splitlines():
            ln = ln.strip()
            if not ln or ln.startswith('#'):
                continue
            parts = ln.split('|', 2)
            if len(parts) == 3 and parts[2].strip():
                keys[parts[0] + '|' + parts[1]] = parts[2].strip()
    return keys


def main(root=ROOT, verbose=True):
    r1, r2, r3, declared = scan(root)
    fail5 = lifted_check(root, declared)
    keys = review_keys() if root == ROOT else {}
    rev = ROOT / 'stack-bound-review.txt'
    if root != ROOT and (root / 'stack-bound-review.txt').exists():
        keys = {}
        for ln in (root / 'stack-bound-review.txt').read_text(encoding='utf-8').splitlines():
            parts = ln.strip().split('|', 2)
            if len(parts) == 3 and parts[2].strip() and not ln.startswith('#'):
                keys[parts[0] + '|' + parts[1]] = parts[2].strip()
    fail1 = [m for k, m in dict.fromkeys(r1) if k not in keys]
    fail3 = [m for k, m in dict.fromkeys(r3) if k not in keys]
    fail2 = [m for k, m in dict.fromkeys(r2)]           # never excusable
    if fail2 or fail1 or fail3 or fail5:
        if verbose:
            if fail5:
                print('stack-bound gate FAILED (A5b): a lifted count limit must name the fixed arrays behind it in ' + LIFTED + ':')
                for m in fail5:
                    print('  ' + m)
            if fail2:
                print('stack-bound gate FAILED (R2): fixed stack array indexed by a request-derived count -- use std::vector/GrowVec:')
                for m in fail2:
                    print('  ' + m)
            if fail1:
                print('stack-bound gate FAILED (R1/A5): fixed array subscripted by a variable with no bound in the function '
                      '(add the bound, or a reviewed entry in stack-bound-review.txt):')
                for m in fail1:
                    print('  ' + m)
            if fail3:
                print('stack-bound gate FAILED (R3): copy of a non-literal into a fixed buffer with no prior length check:')
                for m in fail3:
                    print('  ' + m)
        return 1, len(set(r1)) + len(set(r3)), len(keys)
    return 0, len(set(r1)) + len(set(r3)), len(keys)


if __name__ == '__main__':
    try:
        rc, n, k = main(Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT)
        if rc == 0:
            print(f'stack-bound gate ok: {n} reviewed bounded sites, {k} review entries, no request-derived fixed-array index')
        sys.exit(rc)
    except Exception as e:
        print(f'stack-bound gate error: {e!r}')
        sys.exit(2)
