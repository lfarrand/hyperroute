"""Check backend identity, process audits, and session bytes for fresh and resumed timings."""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "bench/gridless_rt"))
import time_board


def _audit(pid=1000, samples=4, max_gap_s=0.1, seen_child=True, foreign_pids=None,
           accepted=True):
    return {
        "pid": pid,
        "samples": samples,
        "max_gap_s": max_gap_s,
        "seen_child": seen_child,
        "foreign_pids": [] if foreign_pids is None else list(foreign_pids),
        "accepted": accepted,
    }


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
        self.run_calls = []
        self.audit_queues = {}
        self.next_pid = 1000

    def _next_audit(self, folder_name, child, stop, timeout, start):
        queue = self.audit_queues.get(folder_name)
        if queue:
            entry = dict(queue.pop(0))
            return entry
        self.next_pid += 1
        return _audit(pid=self.next_pid, samples=5, max_gap_s=0.12, seen_child=True,
                      foreign_pids=[], accepted=True)

    def run_pair(self, mode, exe, flags, name, dsn, rules, out, idx, **kwargs):
        folder_name = f"r{idx+1}_{mode}"
        self.run_calls.append((idx + 1, mode))
        folder = self.root / folder_name
        folder.mkdir(exist_ok=True)
        @contextmanager
        def job(cmd, stdout, stderr):
            stderr.write(self.logs[mode].encode())
            yield Mock(pid=self.next_pid + 1, wait=lambda timeout: 0), lambda: None

        def fake_observe(child, stop, timeout, start):
            return self._next_audit(folder_name, child, stop, timeout, start)

        with patch.object(time_board, "windows_job_process", job), \
             patch.object(time_board, "await_quiet", return_value=0.25), \
             patch.object(time_board, "observe", side_effect=fake_observe):
            kwargs["runner"]([exe], 30)
        (folder / "board.ses").write_bytes(b"same" if self.same else mode.encode())
        (folder / "board.json").write_text('{"work": {}, "large_pages": false}')
        return {"variant": mode, "round": idx+1, "wall_s": 1}

    def measure(self, argv):
        with patch.dict(os.environ), patch.object(sys, "argv", argv), \
             patch.object(time_board, "run_once", self.run_pair):
            time_board.main()

    def _reset_outputs(self):
        if self.result.exists():
            self.result.unlink()
        for child in list(self.root.iterdir()):
            if child.is_dir():
                shutil.rmtree(child)
        self.run_calls.clear()
        self.audit_queues.clear()

    def _write_audit_both(self, data, row_idx, attempts):
        row = data["runs"][row_idx]
        folder = self.root / f"r{row['round']}_{row['variant']}"
        row["process_audit"] = attempts
        (folder / "process-audit.jsonl").write_text(
            "".join(json.dumps(entry) + "\n" for entry in attempts),
            encoding="utf-8",
        )
        self.result.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")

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
                self._reset_outputs()
                for mode in ("rt", "async"):
                    self.logs[mode] = idle[mode].replace("builds=1", f"builds={int(not empty)}")
                with self.subTest(argv=argv, empty=empty):
                    args = argv + ["--include-async"]
                    self.measure(args)
                    before = self.result.read_bytes()
                    self.run_calls.clear()
                    self.measure(args + ["--resume"])
                    self.assertEqual(self.run_calls, [])
                    self.assertEqual(self.result.read_bytes(), before)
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

    def test_exclusive_valid_retry_and_complete_resume(self):
        self.same = True
        for argv in (self.argv, self.argv[:-2]):
            with self.subTest(manifest=(argv is self.argv)):
                self._reset_outputs()
                self.audit_queues["r1_cpu"] = [
                    _audit(pid=2001, samples=1, max_gap_s=0.05, seen_child=False, accepted=False),
                    _audit(pid=2002, samples=6, max_gap_s=0.2, seen_child=True, accepted=True),
                ]
                self.audit_queues["r1_async"] = [
                    _audit(pid=3001, samples=3, max_gap_s=0.1, seen_child=True,
                           foreign_pids=[9001], accepted=False),
                    _audit(pid=3002, samples=4, max_gap_s=1.25, seen_child=True,
                           foreign_pids=[], accepted=False),
                    _audit(pid=3003, samples=5, max_gap_s=1.0, seen_child=True,
                           foreign_pids=[], accepted=True),
                ]
                args = argv + ["--include-async", "--exclusive"]
                self.measure(args)
                data = json.loads(self.result.read_text())
                self.assertTrue(data["exclusive"])
                self.assertEqual(data["process_checks"], time_board.PROCESS_CHECKS)
                self.assertEqual(len(data["runs"]), 9)
                self.assertEqual(len(data["runs"][0]["process_audit"]), 2)
                self.assertEqual(len(data["runs"][1]["process_audit"]), 3)
                results_bytes = self.result.read_bytes()
                ses_bytes = {
                    (r["round"], r["variant"]): (self.root / f"r{r['round']}_{r['variant']}/board.ses").read_bytes()
                    for r in data["runs"]
                }
                audit_bytes = {
                    (r["round"], r["variant"]): (
                        self.root / f"r{r['round']}_{r['variant']}/process-audit.jsonl"
                    ).read_bytes()
                    for r in data["runs"]
                }
                with patch.object(sys, "argv", args + ["--resume"]), \
                     patch.object(time_board, "run_once", side_effect=AssertionError("unexpected run")):
                    time_board.main()
                self.assertEqual(self.result.read_bytes(), results_bytes)
                for key, expected in ses_bytes.items():
                    self.assertEqual((self.root / f"r{key[0]}_{key[1]}/board.ses").read_bytes(), expected)
                for key, expected in audit_bytes.items():
                    self.assertEqual(
                        (self.root / f"r{key[0]}_{key[1]}/process-audit.jsonl").read_bytes(), expected
                    )

    def test_partial_resume_preserves_prefix_bytes(self):
        self.same = True
        for argv in (self.argv, self.argv[:-2]):
            for exclusive in (False, True):
                with self.subTest(manifest=(argv is self.argv), exclusive=exclusive):
                    self._reset_outputs()
                    extra = ["--include-async"] + (["--exclusive"] if exclusive else [])
                    args = argv + extra
                    self.audit_queues["r1_async"] = [
                        _audit(pid=4001, samples=2, max_gap_s=0.1, seen_child=True,
                               foreign_pids=[8888], accepted=False),
                        _audit(pid=4002, samples=6, max_gap_s=0.15, seen_child=True,
                               foreign_pids=[], accepted=True),
                    ]
                    self.measure(args)
                    full = json.loads(self.result.read_text())
                    prefix_rows = full["runs"][:3]
                    partial = dict(full, runs=prefix_rows)
                    self.result.write_text(json.dumps(partial, indent=2) + "\n")
                    for row in full["runs"][3:]:
                        shutil.rmtree(self.root / f"r{row['round']}_{row['variant']}")
                    if exclusive:
                        # An interrupted earlier attempt left an orphaned journal in an uncompleted folder.
                        orphan = self.root / "r2_async"
                        orphan.mkdir(exist_ok=True)
                        (orphan / "process-audit.jsonl").write_text('{"stale": true}\n', encoding="utf-8")
                    saved_prefix_files = {}
                    for row in prefix_rows:
                        folder = self.root / f"r{row['round']}_{row['variant']}"
                        saved_prefix_files[(row["round"], row["variant"], "ses")] = (folder / "board.ses").read_bytes()
                        saved_prefix_files[(row["round"], row["variant"], "stderr")] = (
                            folder / "stderr.log"
                        ).read_bytes()
                        if exclusive:
                            saved_prefix_files[(row["round"], row["variant"], "audit")] = (
                                folder / "process-audit.jsonl"
                            ).read_bytes()
                    self.run_calls.clear()
                    self.measure(args + ["--resume"])
                    self.assertEqual(
                        self.run_calls,
                        [(2, "async"), (2, "rt"), (2, "cpu"), (3, "rt"), (3, "cpu"), (3, "async")],
                    )
                    resumed = json.loads(self.result.read_text())
                    self.assertEqual(resumed["runs"][:3], prefix_rows)
                    self.assertEqual(len(resumed["runs"]), 9)
                    for (rnd, variant, kind), expected in saved_prefix_files.items():
                        name = {"ses": "board.ses", "stderr": "stderr.log", "audit": "process-audit.jsonl"}[kind]
                        self.assertEqual((self.root / f"r{rnd}_{variant}" / name).read_bytes(), expected)
                    # Complete resume must do no work and keep results.json byte-identical.
                    completed_bytes = self.result.read_bytes()
                    with patch.object(sys, "argv", args + ["--resume"]), \
                         patch.object(time_board, "run_once", side_effect=AssertionError("unexpected run")):
                        time_board.main()
                    self.assertEqual(self.result.read_bytes(), completed_bytes)

    def test_exclusive_resume_rejects_unaudited_prefix_and_mode_mismatch(self):
        self.same = True
        for prefix_len in (3, 9):
            with self.subTest(prefix_len=prefix_len):
                self._reset_outputs()
                base_args = self.argv + ["--include-async"]
                self.measure(base_args)
                data = json.loads(self.result.read_text())
                data["runs"] = data["runs"][:prefix_len]
                self.result.write_text(json.dumps(data, indent=2) + "\n")
                # 1. Resuming a non-exclusive prefix with --exclusive fails closed before starting any run.
                with patch.object(sys, "argv", base_args + ["--exclusive", "--resume"]), \
                     patch.object(time_board, "run_once", side_effect=AssertionError("unexpected run")):
                    with self.assertRaisesRegex(ValueError, "exclusive process checks"):
                        time_board.main()
                # 2. Legacy state lacking the "exclusive" key also fails closed.
                legacy = dict(data)
                legacy.pop("exclusive", None)
                self.result.write_text(json.dumps(legacy, indent=2) + "\n")
                with patch.object(sys, "argv", base_args + ["--exclusive", "--resume"]), \
                     patch.object(time_board, "run_once", side_effect=AssertionError("unexpected run")):
                    with self.assertRaisesRegex(ValueError, "exclusive process checks"):
                        time_board.main()
                # 3. Forged top-level exclusive flags without row process_audit fail closed.
                forged = dict(data, exclusive=True, process_checks=dict(time_board.PROCESS_CHECKS))
                self.result.write_text(json.dumps(forged, indent=2) + "\n")
                with patch.object(sys, "argv", base_args + ["--exclusive", "--resume"]), \
                     patch.object(time_board, "run_once", side_effect=AssertionError("unexpected run")):
                    with self.assertRaisesRegex(ValueError, "missing process audit"):
                        time_board.main()
        # 4. Exclusive state cannot be resumed without --exclusive.
        self._reset_outputs()
        self.measure(self.argv + ["--include-async", "--exclusive"])
        with patch.object(sys, "argv", self.argv + ["--include-async", "--resume"]), \
             patch.object(time_board, "run_once", side_effect=AssertionError("unexpected run")):
            with self.assertRaisesRegex(ValueError, "resume exclusive mode differs"):
                time_board.main()

    def test_exclusive_resume_rejects_missing_or_changed_process_log(self):
        self.same = True
        cases = (
            ("missing_log", "missing process audit log"),
            ("empty_log", "empty process audit log"),
            ("bad_json", "malformed process audit log"),
            ("blank_line", "malformed process audit log"),
            ("altered_log_pid", "process audit mismatch"),
            ("extra_log_line", "process audit mismatch"),
            ("altered_results_audit", "process audit mismatch"),
        )
        for prefix_len in (3, 9):
            for case, pattern in cases:
                with self.subTest(prefix_len=prefix_len, case=case):
                    self._reset_outputs()
                    args = self.argv + ["--include-async", "--exclusive"]
                    self.measure(args)
                    data = json.loads(self.result.read_text())
                    data["runs"] = data["runs"][:prefix_len]
                    self.result.write_text(json.dumps(data, indent=2) + "\n")
                    log_path = self.root / "r1_async/process-audit.jsonl"
                    if case == "missing_log":
                        log_path.unlink()
                    elif case == "empty_log":
                        log_path.write_text("", encoding="utf-8")
                    elif case == "bad_json":
                        log_path.write_text("{not-json\n", encoding="utf-8")
                    elif case == "blank_line":
                        log_path.write_text(log_path.read_text(encoding="utf-8") + "\n", encoding="utf-8")
                    elif case == "altered_log_pid":
                        entries = [json.loads(line) for line in log_path.read_text(encoding="utf-8").splitlines()]
                        entries[-1]["pid"] += 1
                        log_path.write_text(
                            "".join(json.dumps(e) + "\n" for e in entries), encoding="utf-8"
                        )
                    elif case == "extra_log_line":
                        text = log_path.read_text(encoding="utf-8")
                        log_path.write_text(text + text, encoding="utf-8")
                    elif case == "altered_results_audit":
                        data["runs"][1]["process_audit"][-1]["wall_s"] += 1.0
                        self.result.write_text(json.dumps(data, indent=2) + "\n")
                    with patch.object(sys, "argv", args + ["--resume"]), \
                         patch.object(time_board, "run_once", side_effect=AssertionError("unexpected run")):
                        with self.assertRaisesRegex(ValueError, pattern):
                            time_board.main()

    def test_exclusive_resume_rejects_gap_competing_unseen_and_unaccepted(self):
        self.same = True
        good = {
            "pid": 5001, "samples": 8, "max_gap_s": 0.12, "seen_child": True,
            "foreign_pids": [], "accepted": True, "wait_s": 0.25, "wall_s": 1.0,
        }
        invalid_cases = (
            ("gap_over_1s_forged_accept", [dict(good, max_gap_s=1.0001, accepted=True)],
             "sampling gap exceeded 1 s"),
            ("zero_samples_forged_accept", [dict(good, samples=0, accepted=True)],
             "invalid sample count"),
            ("competing_router_forged_accept", [dict(good, foreign_pids=[7777], accepted=True)],
             "competing router observed"),
            ("unseen_child_forged_accept", [dict(good, seen_child=False, accepted=True)],
             "never observed child"),
            ("zero_pid_forged_accept", [dict(good, pid=0, accepted=True)],
             "invalid child PID"),
            ("unaccepted_final", [dict(good, accepted=False)],
             "final process audit attempt was not accepted"),
            ("accepted_before_final", [dict(good, accepted=True), dict(good, pid=5002, accepted=True)],
             "unexpected accepted attempt before final attempt"),
        )
        for prefix_len in (3, 9):
            for name, attempts, pattern in invalid_cases:
                with self.subTest(prefix_len=prefix_len, case=name):
                    self._reset_outputs()
                    args = self.argv + ["--include-async", "--exclusive"]
                    self.measure(args)
                    data = json.loads(self.result.read_text())
                    data["runs"] = data["runs"][:prefix_len]
                    self._write_audit_both(data, 1, attempts)
                    with patch.object(sys, "argv", args + ["--resume"]), \
                         patch.object(time_board, "run_once", side_effect=AssertionError("unexpected run")):
                        with self.assertRaisesRegex(ValueError, pattern):
                            time_board.main()

    def test_every_backend_and_worker_summary_checked_fresh_and_resumed(self):
        self.same = True
        clean_rt = "persistent_rt builds=1 batches=2 probes=10 free_edges=3\n"
        clean_async = "rt_async queued=4 dropped=1 late=0 conflicts=0 failed=0\n"
        # Valid multiple clean summaries are summed and preserved across resume.
        for argv in (self.argv, self.argv[:-2]):
            with self.subTest(valid_multi=True, manifest=(argv is self.argv)):
                self._reset_outputs()
                self.logs["rt"] = clean_rt + "persistent_rt builds=0 batches=0 probes=0 free_edges=0\n"
                self.logs["async"] = (
                    clean_async + clean_rt
                    + "rt_async queued=0 dropped=0 late=0 conflicts=0 failed=0\n"
                    + "persistent_rt builds=0 batches=0 probes=0 free_edges=0\n"
                )
                args = argv + ["--include-async"]
                self.measure(args)
                data = json.loads(self.result.read_text())
                async_row = data["runs"][1]
                self.assertEqual(async_row["rt_reports"], 2)
                self.assertEqual(async_row["async_reports"], 2)
                self.assertEqual(async_row["queued"], 4)
                self.assertEqual(async_row["builds"], 1)
                saved_bytes = self.result.read_bytes()
                with patch.object(sys, "argv", args + ["--resume"]), \
                     patch.object(time_board, "run_once", side_effect=AssertionError("unexpected run")):
                    time_board.main()
                self.assertEqual(self.result.read_bytes(), saved_bytes)

        # Invalid second summary on fresh run (with and without manifest).
        bad_logs = (
            ("second_failed", "async",
             clean_async + clean_rt
             + "rt_async queued=2 dropped=0 late=0 conflicts=0 failed=1\n" + clean_rt,
             "async worker error"),
            ("second_conflict", "async",
             clean_async + clean_rt
             + "rt_async queued=2 dropped=0 late=0 conflicts=1 failed=0\n" + clean_rt,
             "async worker error"),
            ("worker_exception_line", "async",
             clean_async + clean_rt + "async RT worker failed: VK_ERROR_DEVICE_LOST\n",
             "async worker error"),
            ("missing_second_async_summary", "async",
             clean_async + clean_rt + clean_rt,
             "invalid async worker counters"),
            ("unexpected_async_in_rt", "rt",
             clean_rt + clean_async,
             "invalid async worker counters"),
            ("unexpected_rt_in_cpu", "cpu",
             clean_rt,
             "unexpected RT activity"),
            ("malformed_second_async", "async",
             clean_async + clean_rt + "rt_async queued=1 failed=bad\n",
             "malformed async worker summary"),
        )
        for argv in (self.argv, self.argv[:-2]):
            for name, target_mode, bad_log, pattern in bad_logs:
                with self.subTest(fresh=name, manifest=(argv is self.argv)):
                    self._reset_outputs()
                    self.logs = {
                        "cpu": "",
                        "rt": clean_rt,
                        "async": clean_async + clean_rt,
                    }
                    self.logs[target_mode] = bad_log
                    with self.assertRaisesRegex(RuntimeError, pattern):
                        self.measure(argv + ["--include-async"])

        # Resumed run must catch bad or missing stderr.log even when results.json looks clean.
        for prefix_len in (3, 9):
            for name, target_mode, bad_log, pattern in bad_logs:
                with self.subTest(resume=name, prefix_len=prefix_len):
                    self._reset_outputs()
                    self.logs = {
                        "cpu": "",
                        "rt": clean_rt,
                        "async": clean_async + clean_rt,
                    }
                    args = self.argv + ["--include-async"]
                    self.measure(args)
                    data = json.loads(self.result.read_text())
                    data["runs"] = data["runs"][:prefix_len]
                    self.result.write_text(json.dumps(data, indent=2) + "\n")
                    (self.root / f"r1_{target_mode}/stderr.log").write_text(bad_log, encoding="utf-8")
                    with patch.object(sys, "argv", args + ["--resume"]), \
                         patch.object(time_board, "run_once", side_effect=AssertionError("unexpected run")):
                        with self.assertRaisesRegex(RuntimeError, pattern):
                            time_board.main()
            with self.subTest(resume="missing_stderr", prefix_len=prefix_len):
                self._reset_outputs()
                self.logs = {"cpu": "", "rt": clean_rt, "async": clean_async + clean_rt}
                args = self.argv + ["--include-async"]
                self.measure(args)
                data = json.loads(self.result.read_text())
                data["runs"] = data["runs"][:prefix_len]
                self.result.write_text(json.dumps(data, indent=2) + "\n")
                (self.root / "r1_async/stderr.log").unlink()
                with patch.object(sys, "argv", args + ["--resume"]), \
                     patch.object(time_board, "run_once", side_effect=AssertionError("unexpected run")):
                    with self.assertRaisesRegex(RuntimeError, "missing stderr log"):
                        time_board.main()


if __name__ == "__main__":
    unittest.main()
