# SPDX-License-Identifier: AGPL-3.0-or-later
"""Unit tests for the mutation reporter and code quality workflow config."""

import contextlib
import io
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mutation


class MutationRunnerTest(unittest.TestCase):
    def test_outcome_requires_assertion_failure(self):
        xml = ('<Catch2TestRun><TestCase name="check"><Section name="scalar">'
               '<Expression success="false"/></Section></TestCase>'
               '<OverallResults successes="0" failures="1" skips="0"/></Catch2TestRun>')
        self.assertEqual(mutation.outcome(42, xml, "check"), ("killed", {"scalar"}))
        self.assertEqual(mutation.outcome(1, xml, "check"), ("killed", {"scalar"}))
        xml2 = xml.replace('failures="1"', 'failures="2"')
        self.assertEqual(mutation.outcome(2, xml2, "check"), ("killed", {"scalar"}))
        for code, report in [(2, xml), (139, xml), (-11, xml), (0, xml),
                             (42, xml.replace("Expression", "Exception")),
                             (42, xml.replace("check", "wrong")), (42, xml.replace("TestCase", "Other"))]:
            with self.subTest(code=code, report=report), self.assertRaises(RuntimeError):
                mutation.outcome(code, report, "check")

    def test_missing_assertions_and_skips_are_invalid(self):
        xml = ('<Catch2TestRun><TestCase name="check"/>'
               '<OverallResults successes="1" failures="0" skips="0"/></Catch2TestRun>')
        self.assertEqual(mutation.outcome(0, xml, "check"), ("passed", set()))
        for invalid in (xml.replace('successes="1"', 'successes="0"'), xml.replace('skips="0"', 'skips="1"')):
            with self.assertRaises(RuntimeError):
                mutation.outcome(0, invalid, "check")

    @patch.object(mutation.subprocess, "run")
    def test_check_escapes_comma_in_catch_filter(self, run):
        xml = (f'<Catch2TestRun><TestCase name="{mutation.MARGIN}"/>'
               '<OverallResults successes="1" failures="0" skips="0"/></Catch2TestRun>')
        run.return_value = subprocess.CompletedProcess([], 0, stdout=xml)
        self.assertEqual(mutation.check(self.source, mutation.MARGIN), ("passed", set()))
        self.assertEqual(run.call_args.args[0][1], mutation.MARGIN.replace(",", r"\,"))

    def test_copy_build_tree_verifies_cmake_and_required_inputs(self):
        repo_root = Path(__file__).resolve().parents[2]
        with tempfile.TemporaryDirectory() as work:
            dst = Path(work) / "source"
            cmake_files = mutation.copy_build_tree(repo_root, dst)
            self.assertIn("cmake/build_commit.cmake", cmake_files)
            self.assertIn("cmake/HyperRouteAiRuntime.cmake", cmake_files)
            for rel in mutation.REQUIRED_BUILD_FILES:
                self.assertTrue((dst / rel).is_file(), rel)
            for rel in cmake_files:
                self.assertTrue((dst / rel).is_file(), rel)

    def test_copy_build_tree_rejects_missing_cmake_or_required_files(self):
        def make_minimal_tree(root):
            (root / "CMakeLists.txt").write_text("cmake_minimum_required(VERSION 3.20)\n", encoding="utf-8")
            for folder in mutation.BUILD_COPY_DIRS:
                (root / folder).mkdir(parents=True, exist_ok=True)
            for rel in mutation.REQUIRED_BUILD_FILES:
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("// stub\n", encoding="utf-8")
            for name in dict.fromkeys(m[0] for m in mutation.MUTATIONS):
                (root / "src" / name).write_text("// src\n", encoding="utf-8")

        cases = [
            ("missing_cmakelists", lambda r: (r / "CMakeLists.txt").unlink(), "Missing required build file"),
            ("missing_cmake_dir", lambda r: shutil.rmtree(r / "cmake"), "Missing required build folder"),
            ("missing_build_commit", lambda r: (r / "cmake" / "build_commit.cmake").unlink(),
             "Missing required build input in copy"),
            ("missing_mutation_source", lambda r: (r / "src" / "verify.cpp").unlink(),
             "Missing mutation source in copy"),
        ]
        for label, corrupt, pattern in cases:
            with self.subTest(label=label), tempfile.TemporaryDirectory() as work:
                fake_root = Path(work) / "repo"
                fake_root.mkdir()
                make_minimal_tree(fake_root)
                corrupt(fake_root)
                with self.assertRaisesRegex(RuntimeError, pattern):
                    mutation.copy_build_tree(fake_root, Path(work) / "copy")

    @patch.object(mutation.subprocess, "run")
    def test_main_prepares_real_build_inputs_and_reports_a_survivor(self, configure):
        def inspect_copy(source, build):
            self.assertEqual(configure.call_args.args[0][:5], ["cmake", "-S", source, "-B", build])
            for required in ("cmake/build_commit.cmake", "cmake/HyperRouteAiRuntime.cmake",
                             "experiments/gpu_bga/connections.hpp",
                             "tools/pin_permutation.cpp", "fuzz/fuzz_dsn.cpp",
                             "include/kr/version.hpp.in", "tests/CMakeLists.txt"):
                self.assertTrue((source / required).is_file(), required)
            self.assertTrue(any((source / "docs/troubleshooting").glob("*.md")))
            for name, old, *_ in mutation.MUTATIONS:
                self.assertEqual((source / "src" / name).read_text(encoding="utf-8").count(old), 1, name)
            return {
                "status": "failed",
                "passed": False,
                "controls_checked": [],
                "controls_passed": True,
                "defined": len(mutation.MUTATIONS),
                "tested": 9,
                "detected": 8,
                "missed": 1,
                "not_tested": 0,
                "unavailable_paths": [],
                "faults": [],
            }

        with patch.object(mutation, "measure_report", side_effect=inspect_copy) as runner:
            self.assertTrue(mutation.main([]))
        self.assertFalse(runner.call_args.args[0].exists())

    @patch.object(mutation.subprocess, "run")
    def test_main_json_out_records_pass_and_setup_failure(self, configure):
        with tempfile.TemporaryDirectory() as work:
            pass_json = Path(work) / "sub" / "pass.json"
            ok_report = {
                "status": "passed",
                "passed": True,
                "controls_checked": [mutation.VIA],
                "controls_passed": True,
                "defined": 9,
                "tested": 8,
                "detected": 8,
                "missed": 0,
                "not_tested": 1,
                "unavailable_paths": ["avx512"],
                "faults": [],
            }
            with patch.object(mutation, "measure_report", return_value=ok_report):
                self.assertFalse(mutation.main(["--json-out", str(pass_json)]))
            saved = json.loads(pass_json.read_text(encoding="utf-8"))
            self.assertTrue(saved["passed"])
            self.assertIn("cmake/build_commit.cmake", saved["cmake_files"])

            fail_json = Path(work) / "fail.json"
            configure.side_effect = subprocess.CalledProcessError(1, "cmake")
            with self.assertRaises(subprocess.CalledProcessError):
                mutation.main(["--json-out", str(fail_json)])
            failed = json.loads(fail_json.read_text(encoding="utf-8"))
            self.assertFalse(failed["passed"])
            self.assertEqual(failed["status"], "setup_or_control_failed")
            self.assertEqual(failed["tested"], 0)
            self.assertEqual(failed["detected"], 0)
            with self.assertRaises(subprocess.CalledProcessError):
                mutation.main([])

    @unittest.skipUnless(shutil.which("g++"), "GCC is needed for the warning check")
    def test_verify_mutants_compile_with_warnings_as_errors(self):
        for name, _, replacement, *_ in mutation.MUTATIONS:
            if name != "verify.cpp":
                continue
            with self.subTest(replacement=replacement):
                source = ("extern const double kZeroGap;\n"
                          "bool too_close(double d, double need, double tol) { return " + replacement + "; }")
                subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-fsyntax-only", "-x", "c++", "-"],
                               input=source, text=True, check=True)

    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.source = Path(work.name)
        (self.source / "src").mkdir()
        grouped = {}
        for name, old, *_ in mutation.MUTATIONS:
            snippets = grouped.setdefault(name, [])
            if old not in snippets:
                snippets.append(old)
        self.originals = {}
        for name, snippets in grouped.items():
            path = self.source / "src" / name
            text = "\n".join(snippets)
            path.write_text(text, encoding="utf-8")
            self.originals[path] = text

    def changed(self):
        return [p.name for p, text in self.originals.items() if p.read_text(encoding="utf-8") != text]

    @patch.object(mutation.subprocess, "run")
    def test_isolate_each_fault_and_report_survivors_and_unsupported_cpu(self, build):
        changes = []

        def check(_, case):
            changed = self.changed()
            if changed:
                changes.append(changed)
            result = "killed" if changed == ["geometry.cpp"] else "passed"
            return result, {"reference"} if case == mutation.VIA else set()

        log = io.StringIO()
        with patch.object(mutation, "check", check), contextlib.redirect_stdout(log):
            report = mutation.measure_report(self.source, self.source)
        self.assertEqual(changes, [
            ["geometry.cpp"], ["geometry.cpp"], ["geometry.cpp"],
            ["verify.cpp"], ["verify.cpp"], ["verify.cpp"],
            ["exact_copper_simd.cpp"],
        ])
        self.assertIn("Detected 3/7 faults. Survived: 4. Not tested: 2.", log.getvalue())
        self.assertIn("Unavailable processor paths: avx2, avx512.", log.getvalue())
        self.assertFalse(report["passed"])
        self.assertEqual(report["status"], "failed")
        self.assertEqual(report["defined"], 9)
        self.assertEqual(report["tested"], 7)
        self.assertEqual(report["detected"], 3)
        self.assertEqual(report["missed"], 4)
        self.assertEqual(report["not_tested"], 2)
        self.assertEqual(report["unavailable_paths"], ["avx2", "avx512"])
        self.assertEqual(len(report["faults"]), 9)
        self.assertEqual(self.changed(), [])

    @patch.object(mutation.subprocess, "run")
    def test_measure_all_detected_reports_none_unavailable(self, build):
        def check(_, case):
            if self.changed():
                return "killed", {"reference", "avx2", "avx512"} if case == mutation.VIA else set()
            return "passed", {"reference", "avx2", "avx512"} if case == mutation.VIA else set()

        log = io.StringIO()
        with patch.object(mutation, "check", check), contextlib.redirect_stdout(log):
            missed = mutation.measure(self.source, self.source)
        self.assertEqual(missed, 0)
        self.assertIn("Detected 9/9 faults. Survived: 0. Not tested: 0.", log.getvalue())
        self.assertIn("Unavailable processor paths: none.", log.getvalue())

    @patch.object(mutation.subprocess, "run")
    def test_zero_tested_faults_cannot_pass(self, build):
        only_unavailable = (
            ("exact_copper_simd_avx512.cpp", "T::cmp_le(m, d2, T::set1(q.hi_box_d2_32))",
             "T::cmp_le(m, d2, T::set1(q.hi_box_d2_32 - 1))", mutation.VIA, "avx512"),
            ("exact_copper_simd_avx512.cpp", "T::cmp_le(m, d2, T::set1(q.hi_box_d2_32))",
             "T::cmp_le(m, d2, T::set1(q.hi_box_d2_32 - 2))", mutation.VIA, "avx512"),
        )
        with (patch.object(mutation, "MUTATIONS", only_unavailable),
              patch.object(mutation, "check", return_value=("passed", {"reference"})),
              contextlib.redirect_stdout(io.StringIO()),
              self.assertRaisesRegex(RuntimeError, "No faults were tested")):
            mutation.measure_report(self.source, self.source)

    @patch.object(mutation, "check", return_value=("passed", {"avx2"}))
    @patch.object(mutation.subprocess, "run")
    def test_require_reference_section_even_when_simd_runs(self, build, check):
        with self.assertRaisesRegex(RuntimeError, "scalar via check"):
            mutation.measure(self.source, self.source)
        build.assert_called_once()
        self.assertEqual(self.changed(), [])

    @patch.object(mutation.subprocess, "run")
    def test_changed_sections_invalidate_a_kill_and_restore_source(self, build):
        def check(_, case):
            if self.changed():
                return "killed", {"different"}
            return "passed", {"reference"} if case == mutation.VIA else set()

        with patch.object(mutation, "check", check), self.assertRaisesRegex(RuntimeError, "sections changed"):
            mutation.measure(self.source, self.source)
        self.assertEqual(self.changed(), [])

    @patch.object(mutation, "check", return_value=("passed", {"reference"}))
    @patch.object(mutation.subprocess, "run")
    def test_restore_after_build_error(self, build, check):
        build.side_effect = [None, subprocess.CalledProcessError(1, "cmake")]
        with self.assertRaises(subprocess.CalledProcessError):
            mutation.measure(self.source, self.source)
        self.assertEqual(self.changed(), [])

    @patch.object(mutation, "check", return_value=("passed", {"reference"}))
    @patch.object(mutation.subprocess, "run")
    def test_reject_missing_or_ambiguous_mutation_site(self, build, check):
        path = self.source / "src" / "verify.cpp"
        for text in ("", self.originals[path] * 2):
            with self.subTest(text=text):
                path.write_text(text, encoding="utf-8")
                with self.assertRaisesRegex(RuntimeError, "Expected one mutation site"):
                    mutation.measure(self.source, self.source)
                self.assertEqual(path.read_text(encoding="utf-8"), text)
        # Missing/ambiguous site in verify.cpp must fail before any geometry.cpp rebuild runs.
        self.assertEqual(build.call_count, 2)

    @patch.object(mutation, "check", return_value=("killed", set()))
    @patch.object(mutation.subprocess, "run")
    def test_stop_before_mutating_a_failing_baseline(self, build, check):
        with self.assertRaisesRegex(RuntimeError, "Unchanged test failed"):
            mutation.measure(self.source, self.source)
        build.assert_called_once()
        self.assertEqual(self.changed(), [])

    def test_evaluate_hosted_mutation_job_rejects_skips_and_setup_failures(self):
        good_log = (
            "exact_copper_simd_avx512.cpp: not tested (avx512 unavailable)\n"
            "Detected 8/8 faults. Survived: 0. Not tested: 1.\n"
        )
        skipped = mutation.evaluate_hosted_mutation_job("skipped", good_log)
        self.assertFalse(skipped["passed"])
        self.assertEqual(skipped["status"], "skipped")
        self.assertEqual(skipped["detected"], 0)
        self.assertEqual(skipped["tested"], 0)

        for bad_conclusion in ("failure", "cancelled", "timed_out", "", None):
            with self.subTest(conclusion=bad_conclusion):
                failed = mutation.evaluate_hosted_mutation_job(bad_conclusion, good_log)
                self.assertFalse(failed["passed"])
                self.assertEqual(failed["status"], "setup_or_execution_failed")
                self.assertEqual(failed["detected"], 0)
                self.assertEqual(failed["tested"], 0)

        setup_err = mutation.evaluate_hosted_mutation_job(
            "success",
            "CMake Error: Not a file: /tmp/x/source/cmake/build_commit.cmake\n" + good_log,
        )
        self.assertFalse(setup_err["passed"])
        self.assertEqual(setup_err["status"], "setup_or_execution_failed")
        self.assertEqual(setup_err["detected"], 0)

        missing_summary = mutation.evaluate_hosted_mutation_job("success", "OK\n")
        self.assertFalse(missing_summary["passed"])
        self.assertEqual(missing_summary["status"], "incomplete_report")

        zero_tested = mutation.evaluate_hosted_mutation_job(
            "success", "Detected 0/0 faults. Survived: 0. Not tested: 9.\n"
        )
        self.assertFalse(zero_tested["passed"])
        self.assertEqual(zero_tested["status"], "incomplete_report")

        survivor = mutation.evaluate_hosted_mutation_job(
            "success",
            "exact_copper_simd_avx512.cpp: not tested (avx512 unavailable)\n"
            "Detected 7/8 faults. Survived: 1. Not tested: 1.\n",
        )
        self.assertFalse(survivor["passed"])
        self.assertEqual(survivor["status"], "failed")
        self.assertEqual(survivor["missed"], 1)
        self.assertEqual(survivor["unavailable_paths"], ["avx512"])

        passed = mutation.evaluate_hosted_mutation_job("success", good_log)
        self.assertTrue(passed["passed"])
        self.assertEqual(passed["status"], "passed")
        self.assertEqual(passed["tested"], 8)
        self.assertEqual(passed["detected"], 8)
        self.assertEqual(passed["missed"], 0)
        self.assertEqual(passed["not_tested"], 1)
        self.assertEqual(passed["unavailable_paths"], ["avx512"])


class QualityWorkflowTest(unittest.TestCase):
    def test_quality_workflow_uses_shallow_parent_diff_and_required_jobs(self):
        repo = Path(__file__).resolve().parents[2]
        workflow = repo / ".github" / "workflows" / "quality.yml"
        text = workflow.read_text(encoding="utf-8")
        self.assertNotIn("github.event.before", text)
        self.assertIn("fetch-depth: 2", text)
        self.assertIn("HEAD^1", text)
        self.assertIn("language: c-cpp", text)
        self.assertIn("language: python", text)
        self.assertIn("upload: never", text)
        self.assertIn("if-no-files-found: error", text)
        self.assertIn("-DKR_BUILD_GUI=ON", text)
        self.assertIn("tools/clang_tidy_db.py", text)
        self.assertIn("-D_GLIBCXX_ASSERTIONS", text)
        self.assertIn("python3 tests/python/test_mutation.py", text)
        self.assertIn("tests/mutation.py", text)

        # Hosted quality checks must stay optional, never added to ci.yml required jobs.
        ci_text = (repo / ".github" / "workflows" / "ci.yml").read_text(encoding="utf-8")
        ci_jobs = set(re.findall(r"(?m)^  ([A-Za-z0-9_-]+):\s*$", ci_text))
        for optional_job in ("codeql", "clang-tidy", "hardened", "mutation"):
            self.assertNotIn(optional_job, ci_jobs)

    def test_clang_tidy_header_filter_excludes_fetched_catch2_headers(self):
        config = (Path(__file__).resolve().parents[2] / ".clang-tidy").read_text(encoding="utf-8")
        match = re.search(r"HeaderFilterRegex:\s*'([^']+)'", config)
        self.assertIsNotNone(match)
        pattern = re.compile(match.group(1))
        for header in (
            "/repo/include/kr/router.hpp",
            "/repo/src/exact_copper_simd.hpp",
            "/repo/tests/route_checks.hpp",
        ):
            with self.subTest(header=header):
                self.assertIsNotNone(pattern.search(header))
        self.assertIsNone(
            pattern.search("/repo/build/_deps/catch2-src/src/catch2/catch_tostring.hpp")
        )


if __name__ == "__main__":
    unittest.main()
