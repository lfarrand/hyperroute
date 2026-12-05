"""Check backend identity and session bytes for fresh and resumed timings."""
import json
from contextlib import contextmanager
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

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
        self.logs = {
            "cpu": "",
            "rt": "persistent_rt builds=1 batches=0 probes=0 free_edges=0\n",
            "async": "rt_async queued=0 dropped=0 late=0 conflicts=0 failed=0\n"
                     "persistent_rt builds=1 batches=0 probes=0 free_edges=0\n",
        }
        self.same = False

    def run_pair(self, mode, exe, flags, name, dsn, rules, out, idx, **kwargs):
        folder = self.root / f"r{idx+1}_{mode}"
        folder.mkdir(exist_ok=True)
        @contextmanager
        def job(cmd, stdout, stderr):
            stderr.write(self.logs[mode].encode())
            yield Mock(wait=lambda timeout: 0), None

        with patch.object(time_board, "windows_job_process", job):
            kwargs["runner"]([exe], 30)
        (folder / "board.ses").write_bytes(b"same" if self.same else mode.encode())
        (folder / "board.json").write_text('{"work": {}, "large_pages": false}')
        return {"variant": mode, "round": idx+1, "wall_s": 1}

    def measure(self, argv):
        with patch.dict(os.environ), patch.object(sys, "argv", argv), \
             patch.object(time_board, "run_once", self.run_pair):
            time_board.main()

    def test_cpu_only_is_not_a_gpu_measurement(self):
        self.same = True
        self.logs["rt"] = ""
        self.logs["async"] = ""
        for argv in (self.argv, self.argv[:-2]):
            for extra, mode in (([], "rt"), (["--include-async"], "async")):
                with self.subTest(argv=argv, mode=mode), self.assertRaisesRegex(
                        RuntimeError, f"unexpected RT activity in .*r1_{mode}"):
                    self.measure(argv + extra)

    def test_idle_backend_and_resume(self):
        self.same = True
        idle = self.logs.copy()
        for argv in (self.argv, self.argv[:-2]):
            for empty in (False, True):
                for mode in ("rt", "async"):
                    self.logs[mode] = idle[mode].replace("builds=1", f"builds={int(not empty)}")
                with self.subTest(argv=argv, empty=empty):
                    args = argv + ["--include-async"]
                    self.measure(args)
                    self.measure(args + ["--resume"])
                    data = json.loads(self.result.read_text())
                    row = data["runs"][1]
                    data["runs"][1] = {k: row[k] for k in ("round", "variant", "raw_sha256")}
                    self.result.write_text(json.dumps(data))
                    with self.assertRaisesRegex(RuntimeError, "unexpected RT activity in .*r1_async"):
                        self.measure(args + ["--resume"])

    def test_manifest_does_not_allow_wrong_or_failed_worker(self):
        self.same = True
        worker = self.logs["async"]
        for log, error in ((self.logs["rt"], "invalid async worker"),
                           (worker.replace("failed=0", "failed=1"), "async worker error"),
                           (worker.replace("conflicts=0", "conflicts=1"), "async worker error")):
            self.logs["async"] = log
            with self.subTest(log=log), self.assertRaisesRegex(RuntimeError, error):
                self.measure(self.argv + ["--include-async"])

    def test_resume_cannot_drop_manifest(self):
        self.same = True
        self.measure(self.argv)
        with self.assertRaisesRegex(ValueError, "resume inputs or flags differ"):
            self.measure(self.argv[:-2] + ["--resume"])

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
