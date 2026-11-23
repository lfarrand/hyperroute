"""Exercise the step 18 policy decision with the determinism producer's report format."""
from contextlib import redirect_stdout
import copy
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import check_reserve as score


class ReserveGate(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        capture = self.root / "capture"
        capture.mkdir()
        ses = capture / "video.ses"
        ses.write_bytes(b"(session video)")
        dsn = capture / "video.dsn"
        dsn.write_bytes(b"(pcb video)")
        executable = "1" * 64
        (self.root / "router-sha256.txt").write_text(executable)
        counters = dict(expansions=27, searches=4, connections_routed=3)
        self.board = dict(router=dict(counters, workers=2, stopped_early=False), score=dict(routed=3),
                          class_width_issues=[], off_board=dict(router_agrees=True), timed_out=False, router_exit=2)
        summary = dict(counters, sha256=score.digest(ses))
        runs = {label: dict(summary, workers=count, stopped_early=False, router_exit=2)
                for label, count in (("scored", 8), ("1t", 1), ("8t-a", 8), ("8t-b", 8))}
        row = dict(summary, board="video", ok=True, original_workers=2, max_scratch_mb=8192,
                   supplementary_score=dict(routed=3), supplementary_new_violations=[], project_args=[],
                   dsn_sha256=score.digest(dsn), runs=runs)
        self.data = dict(rows=[row], failures=[], executable_sha256=executable, router_head=score.TRIAL)

    def failures(self, data, targets=True):
        return score.determinism_failures(data, {"video": self.board}, self.root, targets=targets)

    def test_preserves_capped_original_and_requires_actual_eight_workers(self):
        self.assertEqual([], self.failures(self.data))
        for key, value in (("workers", 2), ("expansions", 28), ("searches", 3),
                           ("connections_routed", 4), ("sha256", "3" * 64),
                           ("stopped_early", True), ("router_exit", None)):
            with self.subTest(key=key):
                changed = copy.deepcopy(self.data)
                changed["rows"][0]["runs"]["8t-b"][key] = value
                self.assertTrue(self.failures(changed))
        changed = copy.deepcopy(self.data)
        changed["rows"][0]["supplementary_score"]["routed"] = 2
        self.assertTrue(self.failures(changed))

    def test_determinism_summary_must_pass_and_match_scored_session_and_work(self):
        for targets in (True, False):
            changed = copy.deepcopy(self.data)
            changed["failures"].append("SES differs")
            self.assertIn("SES differs", self.failures(changed, targets))
            for key, value in (("ok", False), ("sha256", "f" * 64), ("expansions", 26)):
                changed = copy.deepcopy(self.data)
                changed["rows"][0][key] = value
                self.assertTrue(self.failures(changed, targets))
        for key, value in (("dsn_sha256", "f" * 64), ("original_workers", 1), ("project_args", ["--different"])):
            changed = copy.deepcopy(self.data)
            changed["rows"][0][key] = value
            with self.assertRaises(ValueError):
                self.failures(changed)
        with self.assertRaises(ValueError):
            self.failures(dict(self.data, rows=self.data["rows"] * 2))

    def test_rules_and_non_target_session_drift(self):
        changed = copy.deepcopy(self.board)
        changed["router"]["connections_routed"] -= 1
        changed["class_width_issues"] = ["width"]
        changed["off_board"]["router_agrees"] = False
        self.assertEqual(len(score.qualification_failures("StickHub", self.board, changed, False)), 4)
        self.assertEqual(score.qualification_failures("video", self.board, self.board, False), [])
        self.assertTrue(score.complete_run(self.board))
        for row in (dict(self.board, timed_out=True), dict(self.board, router_exit=None),
                    dict(self.board, router=dict(self.board["router"], stopped_early=True))):
            self.assertFalse(score.complete_run(row))

    def test_strict_cli_writes_failure_result_before_returning_nonzero(self):
        args = ["control", "reserve", "explained"]
        rejected = dict(passed=False, blocking_failures=["video: SES differs"])
        with patch.object(score, "evaluate", return_value=rejected):
            for suffix, code in (([], 0), (["--require-pass"], 1)):
                stream = io.StringIO()
                with redirect_stdout(stream):
                    self.assertEqual(score.main(args + suffix), code)
                self.assertEqual(json.loads(stream.getvalue()), rejected)
        with patch.object(score, "evaluate", side_effect=FileNotFoundError("target receipt")):
            stream = io.StringIO()
            with redirect_stdout(stream):
                self.assertEqual(score.main(args), 1)
            self.assertFalse(json.loads(stream.getvalue())["passed"])


if __name__ == "__main__":
    unittest.main()
