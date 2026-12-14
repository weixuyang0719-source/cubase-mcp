"""Build 46a (R46) build gate: refuse a raw byte clear/copy of a container-holding struct.

Build 45 cleared static MidiNoteRead objects with memset(&X,0,sizeof(X)) after MidiNoteRead gained a std::deque
(GrowArray) and a std::unordered_map (GrowIdIndex): heap leak, then a zeroed container proxy / sentinel node, then an
access violation on the next find/insert/clear or in the static destructor at exit. This gate runs before every
compile (build_multi_bridge.cmd and prepare_multi_bridge.py) and fails when any memset / memcpy / memmove /
ZeroMemory / CopyMemory / SecureZeroMemory names, as a whole object, a variable or type that holds a container:

  1. collect every struct/class body in the shipped sources (repository root .inc/.hpp/.h/.cpp);
  2. a type is container-holding if its body (or a base) names GrowArray, GrowVec, GrowIdIndex, a std container,
     std::string/wstring, a smart pointer, std::function/optional/variant, or another container-holding type
     (fixpoint);
  3. collect every FILE-SCOPE object (static or global) declared with such a type; build 46: also resolve any other
     name (local, parameter, member) by its nearest preceding declaration in the same file, and member sub-objects
     (`&a.b` sized sizeof(a.b)) by the member's declared type; polymorphic types count as holding;
  4. fail on a raw call whose destination or source argument is that name (`&x`, `x`, `*x`, a cast of them), or
     whose size is sizeof such a type. Arguments wrapped in bridgeTrivialBytes(...) are skipped: that
     wrapper proves trivially-copyable at compile time (bridge-trivial-bytes.hpp).

The compile-time half is the static_asserts (MidiNoteRead non-trivial, bridgeTrivialBytes at every remaining struct
site). Exit 0 = clean, 1 = violation (listed), 2 = gate error. Read only; never edits a file.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
CONTAINER = re.compile(r'\b(GrowArray|GrowVec|GrowIdIndex|std::(vector|deque|list|map|multimap|set|multiset|unordered_map|'
                       r'unordered_multimap|unordered_set|unordered_multiset|basic_string|string|wstring|unique_ptr|'
                       r'shared_ptr|weak_ptr|function|optional|variant|any|mutex))\b')
STRUCT = re.compile(r'\b(?:struct|class)\s+(\w+)\s*(?:final\s*)?(?::\s*([^{;]*))?\{')
CALL = re.compile(r'\b(memset|memcpy|memmove|ZeroMemory|SecureZeroMemory|RtlZeroMemory|CopyMemory|RtlCopyMemory|FillMemory|RtlFillMemory)\s*\(')
# build 46 (round 11 gate gap): any-scope resolution needs to skip keywords that look like a declaration's type word
KEYWORDS = {'return', 'else', 'case', 'delete', 'new', 'sizeof', 'goto', 'throw', 'co_return', 'typedef', 'using', 'struct',
            'class', 'enum', 'union', 'namespace', 'operator', 'const', 'static', 'inline', 'volatile', 'auto', 'decltype', 'if',
            'while', 'for', 'switch', 'do', 'template', 'typename', 'public', 'private', 'protected', 'virtual', 'friend'}
COMMENT = re.compile(r'//[^\n]*|/\*.*?\*/', re.S)
STRING = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])\'')


def strip(text):
    # keep line structure (newlines inside block comments) so reported line numbers stay right
    text = STRING.sub(lambda m: '""', text)
    return COMMENT.sub(lambda m: '\n' * m.group(0).count('\n'), text)


def body_at(text, open_brace):
    depth = 0
    for i in range(open_brace, len(text)):
        c = text[i]
        if c == '{':
            depth += 1
        elif c == '}':
            depth -= 1
            if depth == 0:
                return text[open_brace + 1:i]
    return text[open_brace + 1:]


def split_args(text, start):
    """Arguments of the call whose '(' is at text[start]; returns (args, end)."""
    depth, cur, args = 0, [], []
    for i in range(start, len(text)):
        c = text[i]
        if c in '([{':
            depth += 1
            if depth == 1:
                continue
        elif c in ')]}':
            depth -= 1
            if depth == 0:
                args.append(''.join(cur).strip())
                return args, i
        elif c == ',' and depth == 1:
            args.append(''.join(cur).strip())
            cur = []
            continue
        cur.append(c)
    return args, len(text)


def nearest_type(text, name, before):
    '''Type word of the last declaration of `name` in text[:before] (any scope), or None.'''
    pat = re.compile(r'\b(\w+)(?:\s*<[^;{}()]*>)?\s*[&*]*\s+' + re.escape(name) + r'\s*(?:\[[^\]]*\])?\s*[;=,)\[{(]')
    last = None
    for m in pat.finditer(text, 0, before):
        if m.group(1) not in KEYWORDS:
            last = m.group(1)
    return last


def main():
    files = sorted(p for p in ROOT.iterdir() if p.is_file() and p.suffix in ('.inc', '.hpp', '.h', '.cpp'))
    texts = {p.name: strip(p.read_bytes().decode('utf-8', errors='replace')) for p in files}
    bodies, bases = {}, {}
    for name, t in texts.items():
        for m in STRUCT.finditer(t):
            bodies.setdefault(m.group(1), []).append(body_at(t, m.end() - 1))
            if m.group(2):
                bases.setdefault(m.group(1), set()).update(re.findall(r'\w+', m.group(2)))
    # build 46: a polymorphic type (a virtual member, hence a vptr) is not trivially copyable either -- counted as holding
    holding = {n for n, bs in bodies.items() if any(CONTAINER.search(b) or re.search(r'\bvirtual\b', b) for b in bs)}
    changed = True
    while changed:
        changed = False
        for n, bs in bodies.items():
            if n in holding:
                continue
            words = set(bases.get(n, ()))
            for b in bs:
                words.update(re.findall(r'\b\w+\b', b))
            if words & holding:
                holding.add(n)
                changed = True
    if 'MidiNoteRead' not in holding:
        print('raw-memory gate: MidiNoteRead not recognised as container-holding; the gate itself is broken')
        return 2
    type_alt = '|'.join(sorted(map(re.escape, holding), key=len, reverse=True))
    # File-scope objects only (statics and globals, as MidiNoteRead's were). Local and parameter names such as
    # `out`, `r` or `s` are reused across thousands of unrelated scopes, so a name-only match on them is noise;
    # locals are covered by the compile-time half (bridgeTrivialBytes / static_assert) and the type-size check.
    decl = re.compile(r'(?m)^(?:static\s+|inline\s+)*(?:const\s+)?(?:' + type_alt + r')\s+([^;(){}]*);')
    names = set()
    for t in texts.values():
        for m in decl.finditer(t):
            for part in m.group(1).split(','):
                nm = re.match(r'\s*[&*]*\s*(\w+)', part)
                if nm:
                    names.add(nm.group(1))
    names -= {'const', 'operator', 'return', 'static', 'inline', 'override'}
    # (struct, member) -> the type words the member is declared with in that struct's body (build 46)
    member_types = {}
    mdecl = re.compile(r'(?:^|[;{}])\s*(?:const\s+|mutable\s+|static\s+)*(\w+)(?:\s*<[^;{}()]*>)?\s*[&*]*\s+(\w+)\s*(?:\[[^\]]*\])?\s*(?:=[^;]*|\{[^;]*\})?;')
    for sname, bs in bodies.items():
        for b in bs:
            for dm in mdecl.finditer(b):
                if dm.group(1) not in KEYWORDS:
                    member_types.setdefault((sname, dm.group(2)), set()).add(dm.group(1))
    bad = []
    obj = re.compile(r'^\(*\s*(?:\((?:const\s+)?(?:void|char|unsigned\s+char|uint8_t|BYTE)\s*\*\s*\)\s*)?[&*]?\s*(\w+)\s*\)*$')
    for name, t in texts.items():
        for m in CALL.finditer(t):
            args, _ = split_args(t, m.end() - 1)
            fn = m.group(1)
            ptr_args = args[:2] if fn in ('memcpy', 'memmove', 'CopyMemory', 'RtlCopyMemory') else args[:1]
            size_arg = args[-1] if args else ''
            line = t.count('\n', 0, m.start()) + 1
            why = None
            sm = re.search(r'sizeof\s*\(?\s*\*?\s*(\w+)', size_arg)
            whole = sm.group(1) if sm and '.' not in size_arg and '->' not in size_arg and '[' not in size_arg else None
            for a in ptr_args:
                if a.startswith('bridgeTrivialBytes('):
                    continue
                om = obj.match(a)
                # whole-object clear/copy (`memset(&X,0,sizeof(X))`, `memcpy(p,q,sizeof(*p))`) of a file-scope
                # container-holding object; a fixed-width read into a same-named scalar elsewhere is not one
                if om and om.group(1) in names and whole == om.group(1):
                    why = f'argument "{a}" with size "{size_arg}" clears/copies {om.group(1)}, a file-scope container-holding object'
            if not why and sm and sm.group(1) in holding and '.' not in size_arg and '->' not in size_arg:
                why = f'size "{size_arg}" is sizeof a container-holding type'
            if not why:
                # build 46: a whole-object clear/copy of a LOCAL, parameter or member-scope name: the nearest
                # declaration of that name before the call, in the same file, decides its type
                for a in ptr_args:
                    if a.startswith('bridgeTrivialBytes('):
                        continue
                    om = obj.match(a)
                    if not om or whole != om.group(1):
                        continue
                    typ = nearest_type(t, om.group(1), m.start())
                    if typ in holding:
                        why = f'argument "{a}" with size "{size_arg}" clears/copies {om.group(1)}, declared {typ} (container-holding or polymorphic)'
                        break
            if not why:
                # build 46: a member sub-object `&a.b` / `a->b` sized sizeof(a.b) whose member b is declared with a
                # container-holding type in some struct body
                for a in ptr_args:
                    if a.startswith('bridgeTrivialBytes('):
                        continue
                    mm = re.match(r'^\(*\s*&?\s*\(?\s*(\w+)\s*(?:\.|->)\s*(\w+)\s*\)*$', a)
                    if not mm:
                        continue
                    owner, member = mm.group(1), mm.group(2)
                    expr = re.sub(r'\s+|^&|[()]', '', a)
                    size_expr = re.sub(r'\s+|[()]', '', size_arg)
                    owner_type = nearest_type(t, owner, m.start())   # the object's own declared struct type
                    types = member_types.get((owner_type, member), set())
                    if size_expr.startswith('sizeof') and size_expr[6:] == expr and types & holding:
                        why = f'argument "{a}" clears/copies {owner_type}::{member} of type {sorted(types & holding)[0]} (container-holding)'
                        break
            if why:
                bad.append(f'{name}:{line}: {fn}: {why}')
    # Build 49 (R63/R72): the GrowIdIndex contract, as a source rule. Every non-const GrowArray access bumps the generation
    # and a GrowIdIndex lookup at an unchanged generation trusts its map (a miss is O(1)), so:
    #  (A) the index key (eventId) may be written into an indexed row array (rows/extra/curves) only at FILL time
    #      (index `count++` / `extraCount` / `curveCount` / `count`), unless the function calls touch(): checked for writes
    #      through a reference bound to such a row and for direct `arr[i].eventId=` writes;
    #  (B) `p->eventId=` through a pointer is never a fill-time write (fills bind references): refused unless touch() follows;
    #  (C) a lookup helper (calls GrowIdIndex find with generation()) must not hand out its row through NON-const access of
    #      the array (`&s.extra[i]` on a non-const s bumps the generation, so the next lookup rebuilds: O(n^2) in a loop).
    idx_bad = []
    arrays = r'(?:rows|extra|curves)'
    fill_ok = re.compile(r'\+\+|^\s*(?:\w+\s*(?:\.|->)\s*)*(?:count|extraCount|curveCount)\s*$')
    bind = re.compile(r'(?<![\w&])(?<!const )auto\s*&\s*(\w+)\s*=\s*[\w.>\-]*\b' + arrays + r'\[([^\]]*)\]\s*;')
    direct = re.compile(r'\b' + arrays + r'\[([^\]]*)\]\s*\.\s*eventId\s*=(?!=)')
    arrow = re.compile(r'\b(\w+)\s*->\s*eventId\s*=(?!=)')
    helper = re.compile(r'static\s+[\w:<>]+\s*\*\s*(\w+)\s*\(\s*(?!const\b)([\w:<>]+)\s*&\s*(\w+)\s*,[^{;]*\)\s*\{')
    checked = 0
    for name, t2 in texts.items():
        if name.endswith('_test.cpp') or name.startswith('multi_bridge') or name == 'bridge-grow-array.hpp':
            continue
        def block_rest(text, pos):
            depth = 0
            for i in range(pos, len(text)):
                if text[i] == '{':
                    depth += 1
                elif text[i] == '}':
                    depth -= 1
                    if depth < 0:
                        return text[pos:i]
            return text[pos:]
        def fn_region(pos):
            s = t2.rfind('\nstatic ', 0, pos)
            e = t2.find('\nstatic ', pos)
            return t2[max(s, 0): e if e > 0 else len(t2)]
        for m in bind.finditer(t2):
            checked += 1
            var, index = m.group(1), m.group(2)
            if fill_ok.search(index):
                continue
            region = fn_region(m.start())
            after = block_rest(t2, m.end())   # the binding's own block: the name is out of scope after it closes
            if re.search(r'\b' + re.escape(var) + r'\s*\.\s*eventId\s*=(?!=)', after) and 'touch()' not in region:
                idx_bad.append(f'{name}:{t2.count(chr(10), 0, m.start()) + 1}: eventId written through `{var}` bound to row [{index.strip()}] (not a fill index) without touch()')
        for m in direct.finditer(t2):
            checked += 1
            if fill_ok.search(m.group(1)) or 'touch()' in fn_region(m.start()):
                continue
            idx_bad.append(f'{name}:{t2.count(chr(10), 0, m.start()) + 1}: eventId written into row [{m.group(1).strip()}] (not a fill index) without touch()')
        for m in arrow.finditer(t2):
            checked += 1
            if 'touch()' not in fn_region(m.start()):
                idx_bad.append(f'{name}:{t2.count(chr(10), 0, m.start()) + 1}: eventId written through pointer `{m.group(1)}` without touch()')
        for m in helper.finditer(t2):
            body = body_at(t2, m.end() - 1)
            if 'generation()' not in body:
                continue
            checked += 1
            if re.search(r'&\s*' + re.escape(m.group(3)) + r'\s*\.\s*(?:\w+\s*\.\s*)*' + arrays + r'\s*\[', body):
                idx_bad.append(f'{name}:{t2.count(chr(10), 0, m.start()) + 1}: lookup helper {m.group(1)} returns its row through non-const access of `{m.group(3)}` (bumps the generation: index rebuild per call)')
    if idx_bad:
        print('raw-memory gate FAILED: GrowIdIndex contract (R63/R72): key written after fill without touch(), or a lookup that bumps the generation:')
        for b in idx_bad:
            print('  ' + b)
        return 1
    if bad:
        print('raw-memory gate FAILED: raw byte clear/copy of a container-holding struct (reset by value: X = T()):')
        for b in bad:
            print('  ' + b)
        return 1
    # build 52 (HIGH: build-50 stack overrun in inspect_midi_native_coordinates): stack-bound rules R1-R3
    sys.path.insert(0, str(ROOT))
    import check_stack_bounds
    src, n_sites, n_rev = check_stack_bounds.main(ROOT)
    if src:
        return 1
    print(f'raw-memory gate ok: {len(files)} files, {len(holding)} container-holding types, no raw clear/copy of them; '
          f'GrowIdIndex contract ok ({checked} row-key writes / lookup helpers checked); '
          f'stack-bound gate ok ({n_sites} reviewed bounded sites, no request-derived fixed-array index)')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as e:  # a broken gate must fail the build, not pass it
        print(f'raw-memory gate error: {e!r}')
        sys.exit(2)
