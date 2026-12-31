# SPDX-License-Identifier: AGPL-3.0-or-later
"""Unit tests for the mutation reporter and code quality workflow config."""

import contextlib
import io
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

    @patch.object(mutation.subprocess, "run")
    def test_main_prepares_real_build_inputs_and_reports_a_survivor(self, configure):
        def inspect_copy(source, build):
            self.assertEqual(configure.call_args.args[0][:5], ["cmake", "-S", source, "-B", build])
            for required in ("cmake/build_commit.cmake", "experiments/gpu_bga/connections.hpp",
                             "tools/pin_permutation.cpp", "fuzz/fuzz_dsn.cpp",
                             "include/kr/version.hpp.in", "tests/CMakeLists.txt"):
                self.assertTrue((source / required).is_file(), required)
            self.assertTrue(any((source / "docs/troubleshooting").glob("*.md")))
            for name, old, *_ in mutation.MUTATIONS:
                self.assertEqual((source / "src" / name).read_text(encoding="utf-8").count(old), 1, name)
            return 1

        with patch.object(mutation, "measure", side_effect=inspect_copy) as measure:
            self.assertTrue(mutation.main())
        self.assertFalse(measure.call_args.args[0].exists())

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
            self.assertEqual(mutation.measure(self.source, self.source), 4)
        self.assertEqual(changes, [
            ["geometry.cpp"], ["geometry.cpp"], ["geometry.cpp"],
            ["verify.cpp"], ["verify.cpp"], ["verify.cpp"],
            ["exact_copper_simd.cpp"],
        ])
        self.assertIn("Detected 3/7 faults. Survived: 4. Not tested: 2.", log.getvalue())
        self.assertEqual(self.changed(), [])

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
        path = self.source / "src" / "geometry.cpp"
        for text in ("", self.originals[path] * 2):
            with self.subTest(text=text):
                path.write_text(text, encoding="utf-8")
                with self.assertRaisesRegex(RuntimeError, "Expected one mutation site"):
                    mutation.measure(self.source, self.source)
                self.assertEqual(path.read_text(encoding="utf-8"), text)
        self.assertEqual(build.call_count, 2)

    @patch.object(mutation, "check", return_value=("killed", set()))
    @patch.object(mutation.subprocess, "run")
    def test_stop_before_mutating_a_failing_baseline(self, build, check):
        with self.assertRaisesRegex(RuntimeError, "Unchanged test failed"):
            mutation.measure(self.source, self.source)
        build.assert_called_once()
        self.assertEqual(self.changed(), [])


class QualityWorkflowTest(unittest.TestCase):
    def test_quality_workflow_uses_shallow_parent_diff_and_required_jobs(self):
        workflow = (Path(__file__).resolve().parents[2] / ".github" / "workflows" / "quality.yml")
        text = workflow.read_text(encoding="utf-8")
        self.assertNotIn("github.event.before", text)
        self.assertIn("fetch-depth: 2", text)
        self.assertIn("HEAD^1", text)
        self.assertIn("language: c-cpp", text)
        self.assertIn("language: python", text)
        self.assertIn("upload: never", text)
        self.assertIn("-D_GLIBCXX_ASSERTIONS", text)
        self.assertIn("tests/mutation.py", text)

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
