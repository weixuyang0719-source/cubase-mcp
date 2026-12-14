"""Print an MCP entry for this Python interpreter. Does not edit the user's settings."""
import argparse
import json
import os
from pathlib import Path
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--format", choices=("toml", "json"), default="toml")
    parser.add_argument("--profile", choices=("core", "full", "maintenance"), default="full")
    parser.add_argument("--media-root", type=Path, action="append", default=[])
    parser.add_argument("--sound-root", type=Path, action="append", default=[])
    ns = parser.parse_args()
    if os.name != "nt" or not os.environ.get("LOCALAPPDATA"):
        parser.error("Run on the Windows test PC")
    # Avoid resolving a venv symlink to the system interpreter.
    command = os.path.abspath(sys.executable)
    mailbox = Path(os.environ["LOCALAPPDATA"]) / "Cubase MCP" / "cubase-internals"
    args = ["-I", "-m", "cubase_mcp", "--profile", ns.profile, "--mailbox", str(mailbox)]
    for flag, roots in [("--media-root", ns.media_root), ("--sound-root", ns.sound_root)]:
        for folder in roots:
            if not folder.is_dir():
                parser.error(f"Not a directory: {folder}")
            args.extend([flag, str(folder.resolve())])
    entry = dict(command=command, args=args)
    if ns.format == "json":
        print(json.dumps({"mcpServers": {"cubase": entry}}, ensure_ascii=False, indent=2))
    else:
        print("[mcp_servers.cubase]")
        for k, v in entry.items():
            print(f"{k} = {json.dumps(v, ensure_ascii=False)}")
        print("startup_timeout_sec = 60\ntool_timeout_sec = 300")


if __name__ == "__main__":
    main()
