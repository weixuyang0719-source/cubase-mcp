"""Offline check of the expected Windows x64 Cubase image. Never starts Cubase."""
import argparse
from hashlib import file_digest
import os
from pathlib import Path
from platform import machine
import sys

TARGET = "8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=Path(os.environ.get("ProgramFiles", "")) /
                        "Steinberg" / "Cubase 15" / "Cubase15.exe")
    args = parser.parse_args()
    if sys.platform != "win32" or machine().lower() not in {"amd64", "x86_64"} or sys.maxsize < 2**32:
        parser.exit(2, "Use Windows x64 and 64-bit Python for the native bridge.\n")
    if not args.exe.is_file():
        parser.exit(2, "Cubase15.exe missing. Pass --exe with its local path.\n")
    with args.exe.open("rb") as f:
        actual = file_digest(f, "sha256").hexdigest()
    print("Cubase15.exe | SHA-256", actual)
    if actual != TARGET:
        parser.exit(1, "Unmatched image. Keep to offline tools and do not install this bridge.\n")
    print("Matches the reference image (15.0.30.287). Live behavior remains to be tested.")


if __name__ == "__main__":
    main()
