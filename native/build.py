"""Build only. All generated sources, objects and compiler logs stay outside src."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parent
HOST_SHA = "8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763"
DLL = "CodexMultiBridge.dll"
MANIFEST = "multi_bridge.manifest.json"


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_detail(rows):
    """Check output of the native detail reader with changing synthetic data."""
    assert [r["id"] for r in rows] == list(range(11))
    assert [r["id"] for r in rows if r["ok"]] == [0, 1, 8, 9]
    for r in rows:
        assert r["read_only"] and not r["setter_called"]
        assert ("detail" in r) == (r["id"] in (1, 8, 9))
        if "detail" in r:
            detail = r["detail"]
            assert detail["event_id"] == r["event_id"] and detail["state_token"] == "sampletoken"
            assert ("properties" in detail) == (r["id"] != 8)
            assert ("fades" in detail) == (r["id"] != 9)
    assert rows[2]["error"] == rows[3]["error"] == "audio_detail_frame_unavailable"
    assert rows[4]["error"] == "target_Audio_context_or_payload_changed"
    assert rows[5]["error"] == "active_project_or_history_changed"
    assert rows[6]["error"] == "source_file_frame_changed"
    assert rows[7]["error"] == "Audio_target_membership_or_identity_changed"
    print("PASS 11 synthetic audio detail observations")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=ROOT / "build", help="Output directory")
    args = parser.parse_args()
    out = args.out.resolve()
    if sys.flags.optimize or sys.version_info < (3, 12):
        raise SystemExit("Use Python 3.12+ without -O.")
    if os.name != "nt" or not shutil.which("cl.exe") or not shutil.which("link.exe"):
        raise SystemExit("Run in an x64 Native Tools Command Prompt for Visual Studio with the Windows SDK.")
    if os.environ.get("VSCMD_ARG_TGT_ARCH", "x64").lower() not in ("amd64", "x64"):
        raise SystemExit("Use the x64 compiler target.")
    if out.is_relative_to(ROOT / "src"):
        raise SystemExit("Keep outputs outside src.")
    out.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix="CubaseMCP-build-") as tmp:
        tree = Path(tmp) / "src"
        shutil.copytree(ROOT / "src", tree, ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))
        env = dict(os.environ, TMP=tmp, TEMP=tmp, PYTHONDONTWRITEBYTECODE="1", PYTHONUTF8="1")
        for key in ("CL", "_CL_", "LINK", "_LINK_", "PYTHONOPTIMIZE", "PYTHONPATH"):
            env.pop(key, None)

        def run(cmd):
            subprocess.run(cmd, cwd=tree, env=env, check=True)

        run([sys.executable, "-B", "prepare_multi_bridge.py"])
        metadata = json.loads((tree / MANIFEST).read_text(encoding="utf-8"))
        for group in ("inputs", "generated"):
            for rel, expected in metadata[group].items():
                p = (tree / rel).resolve()
                if not p.is_relative_to(tree) or sha(p)[:16] != expected:
                    raise SystemExit("Generation mismatch: " + rel)
        run([sys.executable, "-B", "check_raw_memory_gate.py"])
        common = ["cl.exe", "/nologo", "/MT", "/EHsc", "/bigobj", "/W4", "/utf-8", "/std:c++17"]
        # Match the reviewed bridge compiler settings. Keep precise floating point,
        # stack cookies and distinct functions even with optimization enabled.
        run(common + ["/O2", "/Ob1", "/fp:precise", "/GS", "/LD", "multi_bridge.cpp",
                      "user32.lib", "winmm.lib", "/link", "/OPT:NOICF", "/OUT:" + DLL])
        # Use the actual archive owner implementation in the offline fixture.
        runtime = (tree / "bridge-runtime-d30.inc").read_text(encoding="utf-8")
        anchor = "namespace d98_archive {\nstatic BridgeArchiveSlot slot;"
        if runtime.count(anchor) != 1:
            raise SystemExit("Archive owner test source not found.")
        start = runtime.index(anchor)
        end = runtime.index("\n}\n}\n", runtime.index("static void stop() {", start)) + 5
        (tree / "harvest.inc").write_text(runtime[start:end], encoding="utf-8")
        # Extract the same implementations used by this bridge.
        start = runtime.index("struct GestureBudget {")
        end = runtime.index("static GestureBudget gestureBudget;", start)
        (tree / "gesture.inc").write_text(runtime[start:end], encoding="utf-8")
        reader = (tree / "audio-source-file-reader.hpp").read_text(encoding="utf-8")
        start = reader.index("static void operation(FILE*f,const char*arg){")
        end = reader.index("#endif", start)
        (tree / "detail-subject.inc").write_text(reader[start:end], encoding="utf-8")
        for test in ("checks", "audio_copy", "phrase_tap", "archive", "bounds_page_test",
                     "volume_journal", "plugin_journal", "guard", "audio_detail"):
            run(common + [str(ROOT / "tests" / f"{test}.cpp"), "/I.", f"/Fe:{test}.exe"])
            cmd = [str(tree / f"{test}.exe")]
            if test == "audio_detail":
                rows = subprocess.check_output(cmd, cwd=tree, env=env).splitlines()
                verify_detail([json.loads(row) for row in rows])
            else:
                run(cmd)
        blob = (tree / DLL).read_bytes()
        if (metadata["build_id"].encode("ascii") not in blob or bytes.fromhex(HOST_SHA) not in blob
                or blob[int.from_bytes(blob[60:64], "little") + 4:][:2] != b"\x64\x86"):
            raise SystemExit("Compiled DLL identity, architecture or host digest mismatch.")
        record = {
            "build_id": metadata["build_id"], "host_sha256": HOST_SHA,
            "dll_sha256": sha(tree / DLL), "manifest_sha256": sha(tree / MANIFEST),
        }
        (tree / "build.json").write_text(json.dumps(record, indent=2) + "\n", encoding="ascii")
        for name in (DLL, MANIFEST, "build.json"):
            shutil.copyfile(tree / name, out / name)
        print(json.dumps(record, indent=2))
        print("Output:", out)


if __name__ == "__main__":
    main()
