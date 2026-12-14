"""Opt-in stdio connectivity smoke test. Prints only coarse diagnostics."""
from __future__ import annotations
import argparse
import asyncio
import json
import os
from pathlib import Path
import re
import sys

from mcp import ClientSession
from mcp.client.stdio import StdioServerParameters, stdio_client


def summary(status: dict) -> dict:
    build = str(status.get("build_id") or "")
    count = status.get("pending_receipts")
    return {
        "connected": status.get("connected") is True,
        "build_id": build if re.fullmatch(r"[a-fA-F0-9]{16}", build) else None,
        "pending_receipts": count if type(count) is int else None,
        "project_open": bool(status.get("active_project")),
    }


async def run(mailbox: Path) -> dict:
    params = StdioServerParameters(
        command=sys.executable,
        args=["-I", "-B", "-m", "cubase_mcp", "--mailbox", str(mailbox), "--profile", "full"],
        env={k: os.environ[k] for k in ("LOCALAPPDATA", "APPDATA", "SYSTEMROOT", "WINDIR", "USERPROFILE")
             if k in os.environ},
    )
    async with stdio_client(params) as (rd, wr), ClientSession(rd, wr) as session:
        await session.initialize()
        tools = await session.list_tools()
        names = {t.name for t in tools.tools}
        if "cubase_status" not in names:
            return {"connected": False, "error": "missing_status_tool"}
        result = await session.call_tool("cubase_status", {})
        if getattr(result, "is_error", False) or getattr(result, "isError", False):
            return {"connected": False, "error": "status_tool_error"}
        data = getattr(result, "structured_content", None) or getattr(result, "structuredContent", None)
        if not data:
            data = json.loads(result.content[0].text)
        return dict(tools=len(names), **summary(data))


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--host", required=True, action="store_true",
                     help="Send cubase_status once to the installed bridge")
    cli.add_argument("--mailbox", type=Path)
    args = cli.parse_args()
    root = args.mailbox or Path(os.environ["LOCALAPPDATA"]) / "Cubase MCP" / "cubase-internals"
    if not root.is_dir():
        cli.exit(2, "Mailbox is missing. Check the bridge installation first.\n")
    try:
        report = asyncio.run(run(root.resolve()))
    except Exception as exc:
        report = {"connected": False, "error": type(exc).__name__}
    print(json.dumps(report, indent=2))
    return 0 if report.get("connected") else 1


if __name__ == "__main__":
    raise SystemExit(main())
