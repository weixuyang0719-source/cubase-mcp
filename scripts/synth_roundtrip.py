"""Edit one synthetic preset through the installed stdio server, entirely offline."""
from __future__ import annotations

import asyncio
import json
import math
import os
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from mcp import ClientSession
from mcp.client.stdio import StdioServerParameters, stdio_client


async def run(root: Path):
    source = root / "before.vital"
    dest = root / "after.vital"
    settings = dict(modulations=[], wavetables=[], env_1_release=0.0, effect_chain_order=0, other_setting=42)
    original = json.dumps(dict(synth_version="1.5.5", settings=settings)).encode("utf-8")
    source.write_bytes(original)
    mailbox = root / "cubase-internals"
    mailbox.mkdir()
    env = {k: os.environ[k] for k in ("SYSTEMROOT", "WINDIR", "PATH", "COMSPEC") if k in os.environ}
    env.update(LOCALAPPDATA=str(root), APPDATA=str(root), CUBASE_BRIDGE_ROOT=str(mailbox))
    params = StdioServerParameters(
        command=sys.executable, cwd=str(root), env=env,
        args=["-I", "-B", "-m", "cubase_mcp", "--profile", "full", "--mailbox", str(mailbox),
              "--state-dir", str(root / "journal")],
    )
    jobs = [
        dict(action="capabilities", plugin="Vital"),
        dict(action="inspect", source=str(source), fields=["env_times_ms"]),
        dict(action="edit", source=str(source), output=str(dest), fields=["env_times_ms"],
             edits=[dict(op="set", params={"env_1_release": "85ms"})]),
        dict(action="compare", source=str(source), against=str(dest)),
        dict(action="inspect", source=str(dest), fields=["env_times_ms"]),
    ]
    async with stdio_client(params) as (rd, wr), ClientSession(rd, wr) as session:
        ready = await session.initialize()
        if ready.server_info.version != "1.3.0":
            raise RuntimeError(f"Expected Cubase MCP 1.3.0, got {ready.server_info.version}")
        reply = await session.call_tool("synth_patch", {"jobs": jobs})
    payload = reply.structured_content or {}
    if reply.is_error or payload.get("status") != "ok":
        raise RuntimeError(f"synth_patch failed: {reply.content[0].text[:500]}")
    rows = {r["index"]: r for r in payload["results"]}
    if set(rows) != set(range(len(jobs))):
        raise RuntimeError("Missing job results")
    edited = rows[2]
    if (edited.get("status") != "saved" or not edited["file_roundtrip"]
            or edited["plugin_verified"] is not False or rows[3]["byte_identical"]):
        raise RuntimeError("Unexpected receipt for an offline change")
    if source.read_bytes() != original or any(mailbox.iterdir()):
        raise RuntimeError("Source or isolated mailbox changed")
    actual = json.loads(dest.read_text(encoding="utf-8"))["settings"]
    if actual["env_1_release"] == 0 or {**actual, "env_1_release": 0.0} != settings:
        raise RuntimeError("Expected only the requested envelope field to change")
    release = rows[4]["state"]["env_times_ms"]["env_1_release"]
    if not math.isclose(release, 85.0, abs_tol=0.01):
        raise RuntimeError(f"Unexpected release {release!r}")
    print("PASS | synth_patch | Vital file | 85 ms | original preserved | no plugin or Cubase")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="cubase-mcp-synth-") as temp:
        asyncio.run(run(Path(temp)))
