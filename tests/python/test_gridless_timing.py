"""CPU/RT timing must reject different session bytes, including on resume."""
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "bench/gridless_rt"))
import time_board


class TimingTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.dsn = self.root / "board.dsn"
        self.dsn.write_bytes(b"dsn")
        manifest = self.root / "manifest.json"
        manifest.write_text(json.dumps({"boards": {"board": {
            "dsn_sha256": time_board.digest(self.dsn), "project_rules": []}}}))
        self.argv = ["time_board", "--dsn", str(self.dsn), "--out", str(self.root),
                     "--exe", str(self.dsn), "--shader", str(self.dsn),
                     "--input-manifest", str(manifest)]
        self.result = self.root / "results.json"

    def run_pair(self, mode, exe, flags, name, dsn, rules, out, idx, **kwargs):
        folder = self.root / f"r{idx+1}_{mode}"
        folder.mkdir()
        (folder / "board.ses").write_bytes(mode.encode())
        (folder / "board.json").write_text('{"work": {}, "large_pages": false}')
        return {"variant": mode, "round": idx+1, "wall_s": 1}

    def test_manifest_rejects_different_sessions(self):
        with patch.dict(os.environ), patch.object(sys, "argv", self.argv), \
             patch.object(time_board, "run_once", self.run_pair):
            with self.assertRaisesRegex(RuntimeError, "session bytes differ in .*r1_cpu"):
                time_board.main()
        self.assertEqual([r["variant"] for r in json.loads(self.result.read_text())["runs"]], ["rt"])

    def test_resume_rejects_previously_accepted_mismatch(self):
        # A legacy results file can have correct per-file hashes for different sessions.
        with patch.dict(os.environ), patch.object(sys, "argv", self.argv), \
             patch.object(time_board, "run_once", self.run_pair):
            with self.assertRaisesRegex(RuntimeError, "session bytes differ"):
                time_board.main()
        data = json.loads(self.result.read_text())
        session = self.root / "r1_cpu/board.ses"
        data["runs"].append(dict(data["runs"][0], variant="cpu", raw_sha256=time_board.digest(session)))
        self.result.write_text(json.dumps(data))
        with patch.object(sys, "argv", self.argv + ["--resume"]), \
             patch.object(time_board, "run_once", side_effect=AssertionError("unexpected run")):
            with self.assertRaisesRegex(RuntimeError, "session bytes differ in .*r1_cpu"):
                time_board.main()


if __name__ == "__main__":
    unittest.main()
