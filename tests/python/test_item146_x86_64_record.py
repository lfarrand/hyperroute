# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Validate the archived ub-3 Linux x86_64 Item 146 audit record."""

import json
from pathlib import Path
import re
import unittest


SWEEP_DIR = (
    Path(__file__).resolve().parents[2]
    / "bench"
    / "sweeps"
    / "2026-12-30_item146-ub3-x86_64-hardened-mutation"
)
RECORD = SWEEP_DIR / "results.json"
README = SWEEP_DIR / "README.md"

LOCAL_HOME_PATH = re.compile(
    r"(?:[a-z]:[\\/]+users[\\/]+|/(?:home|users)/[^\s/\\\"'<>|]+|/var/tmp/|/tmp/)",
    re.IGNORECASE,
)


class Item146X8664RecordTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.record = json.loads(RECORD.read_text(encoding="utf-8"))
        cls.readme_text = README.read_text(encoding="utf-8")

    def test_provenance_and_environment(self):
        r = self.record
        self.assertEqual(r["schema_version"], 1)
        self.assertEqual(r["item"], 146)
        self.assertEqual(r["date"], "2026-12-30")
        self.assertEqual(r["base"], "2829a362f608ff4308aba81e9cd347aa33ee9af8")
        self.assertIs(r["network_isolated"], True)
        self.assertIsNone(r["speed_claim"])

        env = r["environment"]
        self.assertEqual(env["host"], "ub-3")
        self.assertEqual(env["arch"], "x86_64")
        self.assertIn("N100", env["processor"])
        self.assertIs(env["simd_features"]["avx2"], True)
        self.assertIs(env["simd_features"]["avx512"], False)
        self.assertIn("14.3.0", env["compiler"])
        self.assertEqual(env["clang_tidy"], "18.1.8")
        self.assertEqual(env["cppcheck"], "2.19.0")

    def test_hardened_and_baseline_build_flags(self):
        builds = self.record["builds"]
        hard = builds["hardened"]
        rel = builds["release_baseline"]

        self.assertEqual(hard["configuration"], "Release")
        self.assertEqual(hard["build_exit_code"], 0)
        self.assertEqual(hard["cxx_commands"], 959)
        self.assertEqual(hard["forbidden_overrides"], 0)
        for flag in (
            "-O3",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-ffp-contract=off",
            "-D_GLIBCXX_ASSERTIONS",
            "-D_FORTIFY_SOURCE=2",
        ):
            self.assertIn(flag, hard["flags"])
            self.assertEqual(hard["flag_counts"][flag], hard["cxx_commands"])

        self.assertEqual(rel["configuration"], "Release")
        self.assertEqual(rel["build_exit_code"], 0)
        self.assertEqual(rel["cxx_commands"], hard["cxx_commands"])
        self.assertEqual(rel["flag_counts"]["-D_GLIBCXX_ASSERTIONS"], 0)
        self.assertEqual(rel["flag_counts"]["-D_FORTIFY_SOURCE=2"], 0)

        cost = self.record["ci_cost_estimate"]
        self.assertIn("CI-cost estimate", cost["label"])
        self.assertIn("no StudyPC speed claim", cost["label"])
        self.assertAlmostEqual(
            cost["build_delta_seconds"],
            round(hard["build_seconds"] - rel["build_seconds"], 2),
        )
        ct = self.record["ctest"]
        self.assertAlmostEqual(
            cost["ctest_initial_delta_seconds"],
            round(ct["hardened"]["seconds"] - ct["release_baseline"]["seconds"], 2),
        )
        self.assertAlmostEqual(
            cost["ctest_total_delta_seconds"],
            round(
                (ct["hardened"]["seconds"] + ct["hardened"]["serial_rerun"]["seconds"])
                - (
                    ct["release_baseline"]["seconds"]
                    + ct["release_baseline"]["serial_rerun"]["seconds"]
                ),
                2,
            ),
        )
        golden = self.record["golden"]
        self.assertAlmostEqual(
            cost["golden_delta_seconds"],
            round(golden["hardened"]["seconds"] - golden["release_baseline"]["seconds"], 2),
        )

    def test_golden_sessions_and_hash_parity(self):
        golden = self.record["golden"]
        self.assertIs(golden["hardened_matches_release_hashes"], True)
        for mode in ("hardened", "release_baseline"):
            g = golden[mode]
            with self.subTest(mode=mode):
                self.assertEqual(g["exit_code"], 0)
                self.assertEqual(g["tag_cases"], 29)
                self.assertEqual(g["test_golden_cpp_cases"], 3)
                self.assertEqual(g["failures"], 0)
                self.assertEqual(g["skips"], 0)
                self.assertEqual(g["hash_checks"], 12)
                self.assertEqual(g["hash_mismatches"], 0)
                self.assertEqual(len(g["observed_hashes"]), 12)
                for h in g["observed_hashes"]:
                    self.assertRegex(h, r"^0x[0-9a-f]{16}$")
        self.assertEqual(
            golden["hardened"]["observed_hashes"],
            golden["release_baseline"]["observed_hashes"],
        )

    def test_ctest_accounting_and_zero_hardening_traps(self):
        ct = self.record["ctest"]
        self.assertEqual(ct["libstdcxx_assertion_traps"], 0)
        b = ct["breakdown"]
        self.assertEqual(
            b["catch2_cases"] + b["browser_tests"] + b["python_suites"],
            ct["total_targets"],
        )
        self.assertEqual(ct["total_targets"], 5660)

        hard = ct["hardened"]
        rel = ct["release_baseline"]
        self.assertEqual(
            hard["initial_passed"] + hard["initial_skipped"] + hard["initial_failed"],
            ct["total_targets"],
        )
        self.assertEqual(
            hard["distinct_passed"] + hard["distinct_skipped"] + hard["distinct_failed"],
            ct["total_targets"],
        )
        self.assertEqual(
            hard["initial_passed"] + len(hard["serial_rerun"]["passed_ids"]),
            hard["distinct_passed"],
        )
        self.assertEqual(
            len(hard["serial_rerun"]["passed_ids"]) + len(hard["serial_rerun"]["failed_ids"]),
            hard["initial_failed"],
        )
        self.assertEqual(hard["distinct_failed"], 2)
        self.assertEqual(hard["serial_rerun"]["failed_ids"], [4284, 5317])
        self.assertEqual(hard["direct_probe_5317"]["passed"] + hard["direct_probe_5317"]["failed"],
                         hard["direct_probe_5317"]["attempts"])
        self.assertGreater(hard["direct_probe_5317"]["passed"], 0)

        self.assertEqual(
            rel["distinct_passed"] + rel["distinct_skipped"] + rel["distinct_failed"],
            ct["total_targets"],
        )
        self.assertEqual(rel["distinct_failed"], 1)
        self.assertEqual(rel["serial_rerun"]["failed_ids"], [4284])
        self.assertEqual(hard["skipped_ids"], rel["skipped_ids"])
        self.assertEqual(len(hard["skipped_ids"]), 26)

        analyses = {item["ctest_id"]: item for item in ct["failure_analysis"]}
        self.assertEqual(set(analyses), {4284, 5317})
        for item in analyses.values():
            self.assertIs(item["is_libstdcxx_assertion"], False)
        self.assertIs(analyses[4284]["reproduced_in_release_baseline"], True)

    def test_static_analysis_results(self):
        sa = self.record["static_analysis"]
        tidy = sa["clang_tidy"]
        self.assertIs(tidy["config_verified"], True)
        self.assertEqual(
            tidy["checks"],
            [
                "bugprone-branch-clone",
                "bugprone-integer-division",
                "bugprone-sizeof-expression",
                "performance-for-range-copy",
            ],
        )
        self.assertIn("include/kr/", tidy["header_filter_regex"])
        self.assertEqual(tidy["gui"]["file_count"], len(tidy["gui"]["files"]))
        self.assertEqual(tidy["core"]["file_count"], len(tidy["core"]["files"]))
        self.assertEqual(tidy["gui"]["file_count"], 33)
        self.assertEqual(tidy["core"]["file_count"], 23)
        self.assertEqual(tidy["total_files"], 56)
        self.assertIs(tidy["gui"]["warnings_as_errors"], True)
        self.assertEqual(tidy["gui"]["exit_code"], 0)
        self.assertEqual(tidy["core"]["exit_code"], 0)
        self.assertEqual(tidy["gui"]["project_diagnostics"], 0)
        self.assertEqual(tidy["core"]["project_diagnostics"], 0)
        self.assertEqual(tidy["total_project_diagnostics"], 0)
        self.assertEqual(
            tidy["gui"]["non_user_warnings_suppressed"]
            + tidy["core"]["non_user_warnings_suppressed"],
            tidy["total_non_user_warnings_suppressed"],
        )

        cpp = sa["cppcheck"]
        self.assertEqual(cpp["exit_code"], 0)
        self.assertEqual(cpp["errors"], 0)
        self.assertEqual(cpp["warnings"], 40)
        self.assertEqual(sum(cpp["by_id"].values()), cpp["warnings"])
        self.assertEqual(sum(cpp["by_file"].values()), cpp["warnings"])

    def test_x86_64_avx2_mutation_audit(self):
        mut = self.record["mutation"]
        self.assertEqual(mut["reporter_tests"]["passed"], 13)
        self.assertEqual(mut["reporter_tests"]["failed"], 0)

        entry = mut["standalone_entry_point"]
        self.assertEqual(entry["exit_code"], 1)
        self.assertIs(entry["scored"], False)
        self.assertIn("experiments/", entry["cause"])

        for key in ("hardened_measure", "release_measure"):
            run = mut[key]
            with self.subTest(run=key):
                self.assertEqual(run["exit_code"], 0)
                self.assertEqual(run["defined"], 9)
                self.assertEqual(run["tested"], 8)
                self.assertEqual(run["killed"], 8)
                self.assertEqual(run["survived"], 0)
                self.assertEqual(run["not_tested"], 1)
                self.assertEqual(run["kill_rate_percent"], 100.0)
                self.assertIs(run["avx2_tested"], True)
                self.assertIs(run["avx2_killed"], True)
                self.assertIs(run["avx512_tested"], False)
                self.assertEqual(run["restored_baseline_cases_passed"], 6)
                self.assertEqual(run["source_hashes_matched"], 5)

        mutants = mut["mutants"]
        self.assertEqual(len(mutants), 9)
        self.assertEqual([m["id"] for m in mutants], list(range(1, 10)))
        for field in ("hardened_result", "release_result"):
            results = [m[field] for m in mutants]
            self.assertEqual(results.count("killed"), 8)
            self.assertEqual(results.count("unavailable"), 1)
            self.assertEqual(results.count("survived"), 0)

        avx2 = next(m for m in mutants if m["section"] == "avx2")
        self.assertEqual(avx2["source"], "src/exact_copper_simd_avx2.cpp")
        self.assertEqual(avx2["hardened_result"], "killed")
        self.assertEqual(avx2["release_result"], "killed")

        avx512 = next(m for m in mutants if m["section"] == "avx512")
        self.assertEqual(avx512["source"], "src/exact_copper_simd_avx512.cpp")
        self.assertEqual(avx512["hardened_result"], "unavailable")
        self.assertEqual(avx512["release_result"], "unavailable")

        hashes = mut["source_sha256"]
        self.assertEqual(len(hashes), 5)
        for digest in hashes.values():
            self.assertRegex(digest, r"^[0-9a-f]{64}$")

    def test_pure_lf_and_no_local_paths(self):
        for path in (RECORD, README, Path(__file__).resolve()):
            raw = path.read_bytes()
            self.assertNotIn(b"\r\n", raw, f"CRLF detected in {path.name}")
        self.assertNotRegex(json.dumps(self.record, ensure_ascii=False), LOCAL_HOME_PATH)
        self.assertNotRegex(self.readme_text, LOCAL_HOME_PATH)
        self.assertIn("tests/python/test_item146_x86_64_record.py", self.readme_text)


if __name__ == "__main__":
    unittest.main()
