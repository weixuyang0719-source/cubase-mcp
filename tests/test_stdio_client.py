"""Real stdio against a temporary fake server. No Cubase or production mailbox."""
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from scripts import client


FAKE = '''
import json, sys
from pathlib import Path
assert Path(sys.argv[sys.argv.index("--mailbox")+1]).name == "测试目录"
count = 0
for line in sys.stdin:
    req = json.loads(line)
    if "id" not in req:
        continue
    p = req.get("params", {})
    if req["method"] == "initialize":
        result = {"protocolVersion":p["protocolVersion"], "serverInfo":{"name":"fake","version":"1"},
                  "capabilities":{"tools":{}}, "instructions":"说明"}
    elif req["method"] == "tools/list":
        result = {"tools":[{"name":"echo","inputSchema":{"type":"object"}}]}
    else:
        count += 1
        args = p["arguments"]
        result = {"content":[{"type":"text","text":json.dumps(dict(count=count,**args))}]}
    print(json.dumps(dict(jsonrpc="2.0",id=req["id"],result=result)),flush=True)
Path("exited").write_text(str(count))
'''


class LocalClientTest(unittest.TestCase):
    def setUp(self):
        t = TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.root = Path(t.name)
        pkg = self.root / "cubase_mcp"
        pkg.mkdir()
        (pkg / "__init__.py").touch()
        (pkg / "__main__.py").write_text(FAKE, encoding="utf-8")
        self.journal = self.root / "calls.jsonl"
        env = patch.dict(os.environ, CUBASE_MCP_SOURCE=t.name, CUBASE_BRIDGE_ROOT=str(self.root/"测试目录"),
                         CUBASE_MCP_LOG=str(self.journal))
        env.start()
        self.addCleanup(env.stop)

    def test_explicit_client(self):
        with client.Client() as c:
            catalog = c.catalog(self.root)
            tools = json.loads((self.root/"tools.json").read_text("utf-8"))
            self.assertEqual(tools, catalog)
            self.assertIn("inputSchema", tools["echo"])
            hint, original = (self.root/"instructions.txt").read_text("utf-8").split("\n\n", 1)
            self.assertIn("tools.json is a root object mapping tool names to definitions", hint)
            self.assertIn('tools["echo"]["inputSchema"]', hint)
            self.assertEqual(original, "说明")
            self.assertEqual(c.greeting.instructions, original)
            self.assertEqual(c.call("echo", note="弦乐"), {"note":"弦乐", "count":1})
            self.assertEqual(c.call("echo")["count"], 2)
        self.assertEqual((self.root/"exited").read_text(), "2")
        log = [json.loads(line) for line in self.journal.read_text("utf-8").splitlines()]
        self.assertEqual(sum("startup_ms" in row for row in log), 1)
        self.assertEqual(sum("elapsed_ms" in row for row in log), 2)

    def invoke(self, *args, stdin=b""):
        return subprocess.run([sys.executable, "-B", "-X", "utf8", *args],
                              input=stdin, capture_output=True, timeout=30)

    def test_automatic_close_without_with(self):
        proc = self.invoke("-c", "from scripts.client import call; print(call('echo'),call('echo'))")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertNotIn(b"Traceback", proc.stderr)
        self.assertEqual((self.root/"exited").read_text(), "2")

    def test_invalid_escape_no_dispatch_and_batch_stop(self):
        proc = self.invoke(client.__file__, "-", stdin=br'{"tool":"echo","args":{"path":"C:\song"}}')
        self.assertEqual(proc.returncode, 2)
        self.assertIn(b"No requests sent", proc.stderr)
        self.assertFalse(self.journal.exists())
        jobs = self.root / "作曲.json"
        jobs.write_text(json.dumps([{"tool":"echo", "args":{"path":str(jobs)}},
                                    {"tool":"echo", "args":{"result_unknown":True}},
                                    {"tool":"echo"}], ensure_ascii=False), "utf-8-sig")
        proc = self.invoke(client.__file__, jobs)
        self.assertEqual(proc.returncode, 1, proc.stderr)
        self.assertEqual(json.loads(proc.stdout), [{"count":1, "path":str(jobs)},
                                                   {"count":2, "result_unknown":True}])
        self.assertEqual((self.root/"exited").read_text(), "2")


if __name__ == "__main__":
    unittest.main()
