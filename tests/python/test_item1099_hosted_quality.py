# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Validate the Item 1099 hosted code quality evidence sweep on main."""

import json
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
SWEEP_DIR = ROOT / "bench" / "sweeps" / "2027-01-02_item1099-hosted-quality"
RECORD = SWEEP_DIR / "results.json"
README = SWEEP_DIR / "README.md"
ITEM146_README = ROOT / "bench" / "sweeps" / "2026-12-20_item146-quality-audit" / "README.md"

sys.path.insert(0, str(ROOT / "tests"))
import mutation  # noqa: E402

LOCAL_HOME_PATH = re.compile(
    r"(?:[a-z]:[\\/]+users[\\/]+|/(?:home|users)/[^\s/\\\"'<>|]+|/var/tmp/|/tmp/)",
    re.IGNORECASE,
)


class Item1099HostedQualityRecordTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.record = json.loads(RECORD.read_text(encoding="utf-8"))
        cls.readme_text = README.read_text(encoding="utf-8")
        cls.item146_text = ITEM146_README.read_text(encoding="utf-8")

    def test_provenance_and_live_main_dispatch_all_green(self):
        r = self.record
        self.assertEqual(r["schema_version"], 1)
        self.assertEqual(r["item"], 1099)
        self.assertEqual(r["reconciles_item"], 146)
        self.assertEqual(r["reconciles_pr"], 326)
        self.assertEqual(r["date"], "2027-01-02")
        self.assertEqual(r["base_commit"], "cc7cdce8fad4ddb34684054ab7da03299c839f65")
        self.assertIsNone(r["speed_claim"])
        self.assertIs(r["workflows_kept_optional"], True)

        disp = r["hosted_main_dispatch"]
        self.assertEqual(disp["run_id"], 53264940609)
        self.assertEqual(disp["event"], "workflow_dispatch")
        self.assertEqual(disp["ref"], "main")
        self.assertEqual(disp["head_sha"], r["base_commit"])
        self.assertEqual(disp["conclusion"], "success")
        self.assertEqual(set(disp["jobs"]), {"codeql_cpp", "codeql_python", "clang_tidy", "hardened", "mutation"})
        for name, job in disp["jobs"].items():
            with self.subTest(job=name):
                self.assertEqual(job["conclusion"], "success")
                self.assertGreater(job["duration_seconds"], 0)
                self.assertTrue(job["url"].startswith("https://github.com/lfarrand/hyperroute/actions/runs/53264940609/job/"))

    def test_hosted_mutation_counts_and_unavailable_paths(self):
        mut = self.record["hosted_main_dispatch"]["jobs"]["mutation"]
        self.assertIs(mut["controls_passed"], True)
        self.assertEqual(mut["defined"], 9)
        self.assertEqual(mut["tested"], 9)
        self.assertEqual(mut["detected"], 9)
        self.assertEqual(mut["missed"], 0)
        self.assertEqual(mut["not_tested"], 0)
        self.assertEqual(mut["unavailable_paths"], [])
        self.assertEqual(mut["kill_rate_percent"], 100.0)
        self.assertEqual(len(mut["faults"]), 9)
        self.assertEqual([f["id"] for f in mut["faults"]], list(range(1, 10)))
        self.assertTrue(all(f["status"] == "detected" for f in mut["faults"]))

        # Verify evaluator accepts the green hosted run and rejects the 28 Dec setup failure and skipped pushes.
        green = mutation.evaluate_hosted_mutation_job(
            mut["conclusion"], "Detected 9/9 faults. Survived: 0. Not tested: 0.\n"
        )
        self.assertTrue(green["passed"])
        self.assertEqual(green["detected"], 9)

        failed_sched = next(f for f in self.record["historical_failures"] if f["run_id"] == 52301002837)
        self.assertIs(failed_sched["counted_as_pass"], False)
        self.assertEqual(failed_sched["tested"], 0)
        self.assertEqual(failed_sched["detected"], 0)
        sched_eval = mutation.evaluate_hosted_mutation_job("failure", failed_sched["error"])
        self.assertFalse(sched_eval["passed"])
        self.assertEqual(sched_eval["detected"], 0)

        skipped_eval = mutation.evaluate_hosted_mutation_job("skipped", "")
        self.assertFalse(skipped_eval["passed"])
        self.assertEqual(skipped_eval["status"], "skipped")
        self.assertEqual(skipped_eval["detected"], 0)

    def test_sarif_findings_triaged_with_exact_hashes(self):
        jobs = self.record["hosted_main_dispatch"]["jobs"]
        for key in ("codeql_cpp", "codeql_python"):
            self.assertRegex(jobs[key]["sarif_sha256"], r"^[0-9a-f]{64}$")
            self.assertGreater(jobs[key]["sarif_bytes"], 0)

        triage = self.record["sarif_triage"]
        cpp = triage["cpp"]
        self.assertEqual(cpp["total"], 26)
        self.assertEqual(len(cpp["findings"]), 26)
        self.assertEqual(sum(cpp["by_rule"].values()), 26)
        for item in cpp["findings"]:
            self.assertEqual(item["rule_id"], "cpp/integer-multiplication-cast-to-long")
            self.assertTrue(item["disposition"])
            self.assertTrue(item["rationale"])

        py = triage["python"]
        self.assertEqual(py["total"], 8)
        self.assertEqual(len(py["findings"]), 8)
        self.assertEqual(sum(py["by_rule"].values()), 8)
        fixed = [f for f in py["findings"] if f["disposition"] == "fixed_with_regression_test"]
        self.assertEqual(len(fixed), 1)
        self.assertEqual(fixed[0]["rule_id"], "py/insecure-protocol")
        self.assertEqual(fixed[0]["file"], "tools/service_isolation.py")
        self.assertEqual(fixed[0]["line"], 285)

    def test_historical_failures_recorded_with_root_causes(self):
        by_run = {f["run_id"]: f for f in self.record["historical_failures"]}
        for required_run in (51768074906, 52102620938, 52206238291, 52301002837, 53040776296):
            self.assertIn(required_run, by_run)
            entry = by_run[required_run]
            self.assertTrue(entry["root_cause"])
            self.assertTrue(entry["fix_commit"])
            self.assertIn(str(required_run), self.readme_text)

    def test_reconciliation_pure_lf_and_no_local_paths(self):
        self.assertIn("2027-01-02_item1099-hosted-quality/README.md", self.item146_text)
        self.assertIn("53264940609", self.item146_text)
        self.assertIn("tests/python/test_item1099_hosted_quality.py", self.readme_text)
        for path in (RECORD, README, ITEM146_README, Path(__file__).resolve()):
            raw = path.read_bytes()
            self.assertNotIn(b"\r\n", raw, f"CRLF detected in {path.name}")
        self.assertNotRegex(json.dumps(self.record, ensure_ascii=False), LOCAL_HOME_PATH)
        self.assertNotRegex(self.readme_text, LOCAL_HOME_PATH)


if __name__ == "__main__":
    unittest.main()
