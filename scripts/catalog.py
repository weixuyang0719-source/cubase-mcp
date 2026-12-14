"""Inspect an installed local server via real stdio. Never calls a Cubase tool."""
from __future__ import annotations

import argparse
import asyncio
import json
import os
from pathlib import Path
import sys
import tempfile

from mcp import ClientSession
from mcp.client.stdio import StdioServerParameters, stdio_client


async def inventory(profile: str) -> list[dict]:
    with tempfile.TemporaryDirectory(prefix="cubase-mcp-catalog-") as tmp:
        root = Path(tmp)
        mailbox = root / "cubase-internals"
        mailbox.mkdir()
        args = ["-I", "-B", "-m", "cubase_mcp", "--profile", profile, "--mailbox",
                str(mailbox), "--state-dir", str(root / "journal")]
        env = {k: os.environ[k] for k in ("SYSTEMROOT", "WINDIR", "PATH", "COMSPEC") if k in os.environ}
        env.update(LOCALAPPDATA=tmp, APPDATA=tmp, CUBASE_BRIDGE_ROOT=str(mailbox))
        params = StdioServerParameters(command=sys.executable, args=args, cwd=tmp, env=env)
        async with stdio_client(params) as (rd, wr), ClientSession(rd, wr) as session:
            await session.initialize()
            result = await session.list_tools()
            rows = list(result.tools)
            cursor = getattr(result, "nextCursor", None) or getattr(result, "next_cursor", None)
            while cursor:
                result = await session.list_tools(cursor=cursor)
                rows.extend(result.tools)
                cursor = getattr(result, "nextCursor", None) or getattr(result, "next_cursor", None)
        return [t.model_dump(by_alias=True, mode="json", exclude_none=True) for t in rows]


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--profile", default="full", choices=("core", "full", "maintenance"))
    cli.add_argument("--json", type=Path, help="Write complete schemas to a new UTF-8 file")
    cli.add_argument("--tool", help="Print the complete live schema of one registered tool")
    args = cli.parse_args()
    rows = asyncio.run(inventory(args.profile))
    names = [t["name"] for t in rows]
    if not rows or len(set(names)) != len(names):
        raise RuntimeError("Empty or duplicate tool list")
    if args.json:
        with args.json.open("x", encoding="utf-8") as f:
            json.dump(rows, f, ensure_ascii=False, indent=2)
    if args.tool:
        if args.tool not in names:
            cli.error(f"Not registered in {args.profile}: {args.tool}")
        print(json.dumps(rows[names.index(args.tool)], ensure_ascii=False, indent=2))
    else:
        print(f"{args.profile} | {len(rows)} tools | tools/list only")
        for t in rows:
            print(t["name"])


if __name__ == "__main__":
    main()
