"""Pure source dependency closure shared by generation and freshness validation."""
import hashlib
from pathlib import Path
import re

LOCAL_INCLUDE = re.compile(r'^\s*#\s*include\s*"([^"\n]+)"', re.M)

def input_paths(root, components):
    root = Path(root).resolve()
    pending = [root / name for name in ['prepare_multi_bridge.py', 'build_inputs.py',
               'crud_bridge.cpp', 'crud_bridge.inc', 'pending_reply.h', 'build_crud_bridge.cmd', 'plugin-load-preparation.inc', 'bridge-host-ref-gate.hpp', *components]]
    seen = set()
    while pending:
        path = pending.pop().resolve()
        if not path.is_relative_to(root):
            raise ValueError(f'build input leaves source tree: {path}')
        if path in seen:
            continue
        if not path.is_file():
            raise FileNotFoundError(f'missing build input: {path}')
        seen.add(path)
        if path.suffix in ('.cpp', '.inc', '.h', '.hpp'):
            for name in LOCAL_INCLUDE.findall(path.read_text(encoding='utf-8-sig')):
                pending.append(path.parent / name)
    return sorted(seen, key=lambda path: path.relative_to(root).as_posix())

def input_hashes(root, components):
    root = Path(root).resolve()
    return {path.relative_to(root).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()[:16]
            for path in input_paths(root, components)}
