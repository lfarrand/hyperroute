# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 393. A Python suite needs a CI command, including a live one when CTest can skip it."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import textwrap
import unittest

ROOT = Path(__file__).resolve().parents[2]

# Exceptions to the live job only. Each file must still have a CTest registration.
CTEST_SKIPS = {
    "tests/python/test_hidden_windows.py": "Only the Windows build can test console windows.",
    "tests/python/test_native_gpu_variants.py": "Requires the optional emulated GPU engines.",
    "tests/python/test_waffle_adapters.py": "The adapter cases require Node.js.",
    "tests/python/test_live_scene.py": "CTest supplies KR_ROUTER on POSIX. SIGHUP requires Linux.",
    "tests/python/test_fab_sliver_190.py": "CTest supplies KR_ROUTER.",
    "tests/python/test_floorplan_signals.py": "CTest supplies KR_ROUTER.",
    "tests/python/test_region_agreement.py": "CTest supplies KR_ROUTER.",
    "tests/python/test_board_workflow_checks_126.py": "CTest supplies KR_ROUTER.",
}


ROUTER_REQUIRED = {"tests/python/test_" + name + ".py" for name in
                   ("fab_sliver_190", "floorplan_signals", "live_scene", "region_agreement", "board_workflow_checks_126")}


def configured_files(tests):
    """Use CTest's evaluated commands and properties, including generator expressions."""
    paths = set()
    for test in tests:
        command = test.get("command", [])
        properties = {p["name"]: p["value"] for p in test.get("properties", [])}
        if properties.get("DISABLED") or len(command) < 2:
            continue
        script = Path(command[1])
        if not script.is_absolute() or script.parent != ROOT / "tests/python":
            continue
        path = script.relative_to(ROOT).as_posix()
        # Only the native board suite takes a positional fixture. Other arguments can
        # select one class or method, or filter the suite with unittest -k.
        if path == "tests/python/test_native_board_checks.py":
            if len(command) != 3 or Path(command[2]).name not in ("fuzz_kicad_pcb", "fuzz_kicad_pcb.exe"):
                continue
        elif len(command) != 2:
            continue
        if path in ROUTER_REQUIRED:
            env = dict(pair.split("=", 1) for pair in properties.get("ENVIRONMENT", []) if "=" in pair)
            if not Path(env.get("KR_ROUTER", "")).is_file():
                continue
        paths.add(path)
    return paths


def active_ctest_files(build):
    command = ["ctest", "--test-dir", build, "--show-only=json-v1"]
    if os.environ.get("KR_CTEST_CONFIG"):
        command.extend(["-C", os.environ["KR_CTEST_CONFIG"]])
    return configured_files(json.loads(subprocess.check_output(command))["tests"])


def ctest_files(top, tests):
    """Only add_test commands. In tests/ the source directory already includes tests/."""
    top, tests = (re.sub(r"#.*", "", text) for text in (top, tests))
    paths = ctest_paths(top, "tests/")
    if re.search(r"(?m)^\s*add_subdirectory\(tests\)", top):
        paths.update(ctest_paths(tests, ""))
    return paths


def ctest_paths(text, prefix):
    pattern = (r'^\s*add_test\(NAME\s+\S+\s+COMMAND\s+"?\$\{Python3_EXECUTABLE\}"?\s+'
               r'"?\$\{CMAKE_CURRENT_SOURCE_DIR\}/' + prefix + r'(python/test_\w+\.py)"?(?=\s|\))')
    return {"tests/" + path for path in re.findall(pattern, text, re.M)}


def workflow_files(text):
    """Read the run steps used here, not path filters, comments, or other steps' environment."""
    paths, live = set(), set()
    runs_ctest = False
    inactive = re.compile(r"(?im)^[ \t]*if:\s*(?:false|\$\{\{\s*false\s*\}\})\s*(?:#.*)?$")
    for job in re.split(r"(?m)^  (?=[\w-]+:\s*$)", text):
        name = job.partition(":")[0]
        header, *steps = re.split(r"(?m)^      - ", job)
        if inactive.search(header):
            continue
        for step in steps:
            run = re.search(r"(?m)^(?:        )?run: (.*)", step)
            if not run or inactive.search(step):
                continue
            shell = run[1]
            if shell == "|":
                shell = "\n".join(line.strip() for line in step[run.end():].splitlines()
                                  if line.startswith("          "))
            ctest = r"(?m)^ctest --test-dir build --output-on-failure --parallel \d+\s*$"
            if name == "build-test" and re.search(ctest, shell):
                runs_ctest = True
            live_env = r'(?m)^        env:\n(?:          \w+: .*\n)*          KR_REQUIRE_LIVE: "1"$'
            required = name == "kicad-roundtrip" and re.search(live_env, step)
            names = set()
            for line in shell.splitlines():
                # The background jobs must report a failure to the coverage step.
                background = re.fullmatch(r"run_bg (\w+) '(.+) \|\| rc=1'", line)
                if background:
                    if background[1] in names:
                        raise ValueError("duplicate run_bg name: " + background[1])
                    names.add(background[1])
                command = background[2] if background else line
                match = re.fullmatch(r"(?:TILED_VIDEO_DEMO=\S+ )?python3 (?:-S |"
                                     r"-m coverage run --parallel-mode --source=tools,kicad_plugin )?"
                                     r"(tests/python/test_\w+\.py)(?: -v| build-fuzz/fuzz_kicad_pcb)?", command)
                if match:
                    paths.add(match[1])
                    if required:
                        live.add(match[1])
                # Only this method runs live. The whole suite must still run in CTest.
                elif required and command == ("python3 tests/python/test_reverse_path_evidence.py "
                                              "HistoricalPaths.test_native_bottom_via_land_can_change_a_clearance_verdict"):
                    live.add("tests/python/test_reverse_path_evidence.py")
    return paths, live, runs_ctest


class Discovery(unittest.TestCase):
    def test_cmake_resolves_both_directories_and_ignores_lookalikes(self):
        command = ('add_test(NAME case COMMAND "${Python3_EXECUTABLE}"\n'
                   '  "${CMAKE_CURRENT_SOURCE_DIR}/')
        top = 'add_subdirectory(tests)\n' + command + 'tests/python/test_gpu.py")'
        tests = ('test_same.cpp\n# ' + command + 'python/test_same.py")\n'
                 + command + 'python/test_real.py")\n' + command + 'python/test_wrong.py.bak")')
        self.assertEqual(ctest_files(top, tests), {"tests/python/test_gpu.py", "tests/python/test_real.py"})
        self.assertFalse(ctest_files("", tests))

    def test_only_executed_paths_in_the_right_step_count(self):
        workflow = """on:
  pull_request:
    paths:
      - tests/python/test_filter.py
jobs:
  build-test:
      - run: ctest --test-dir build --output-on-failure --parallel 6 -E python
  kicad-roundtrip:
      - name: live
        env:
          KR_REQUIRE_LIVE: "1"
        run: |
          # python3 tests/python/test_comment.py
          echo tests/python/test_echo.py
          run_bg test_lost 'python3 tests/python/test_lost.py || true'
          python3 tests/python/test_partial.py SomeCase.test_one
          python3 tests/python/test_suffix.py.bak
          run_bg test_a 'python3 tests/python/test_a.py || rc=1'
      - run: python3 tests/python/test_b.py
      - name: disabled
        if: false
        run: python3 tests/python/test_disabled.py
  other:
      - name: elsewhere
        env:
          KR_REQUIRE_LIVE: "1"
        run: python3 tests/python/test_c.py
"""
        self.assertEqual(workflow_files(workflow), ({"tests/python/test_a.py", "tests/python/test_b.py",
                                                    "tests/python/test_c.py"}, {"tests/python/test_a.py"}, False))

    def test_live_cases_fail_instead_of_skipping_when_required(self):
        # No router, and -I -S keeps pcbnew out of the interpreter search path.
        cases = [
            ("test_layout_checks_115.py", "LayoutChecks115Tests.test_live_cli_audit_probe_and_determinism",
             "Set KR_ROUTER"),
            ("test_gridless_replay_extract.py", "GridlessReplayExtract.test_real_four_layer_board_has_ordered_physical_spans",
             "No module named 'pcbnew'"),
        ]
        for suite, case, error in cases:
            for required in ("0", "1"):
                with self.subTest(suite=suite, required=required):
                    command = [sys.executable, "-I", "-S", str(ROOT / "tests/python" / suite), case]
                    result = subprocess.run(command, capture_output=True, text=True,
                                            env=dict(os.environ, KR_ROUTER="", KR_REQUIRE_LIVE=required))
                    self.assertEqual(result.returncode, int(required), result.stderr)
                    self.assertIn(error if required == "1" else "skipped=1", result.stderr)

    def test_inactive_jobs_and_steps_do_not_run_suites(self):
        for condition in ("false", "${{ false }}"):
            for indent in ("    ", "        "):
                with self.subTest(condition=condition, indent=indent):
                    workflow = """jobs:
  kicad-roundtrip:
    steps:
      - name: guard
        run: python3 tests/python/test_ci_python.py
"""
                    before = indent + ("steps:" if len(indent) == 4 else "run:")
                    workflow = workflow.replace(before, indent + "if: " + condition + "\n" + before)
                    self.assertEqual(workflow_files(workflow)[0], set())

    def test_background_results_cannot_overwrite_a_failure(self):
        workflow = """jobs:
  kicad-roundtrip:
    steps:
      - run: |
          run_bg one 'python3 tests/python/test_a.py || rc=1'
          run_bg two 'python3 tests/python/test_b.py || rc=1'
"""
        self.assertEqual(len(workflow_files(workflow)[0]), 2)
        with self.assertRaisesRegex(ValueError, "duplicate run_bg name: one"):
            workflow_files(workflow.replace("run_bg two", "run_bg one"))

    def test_configured_ctest_requires_active_tests_and_router(self):
        suite = "tests/python/test_region_agreement.py"
        command = [sys.executable, str(ROOT / suite)]
        router = {"name": "ENVIRONMENT", "value": ["KR_ROUTER=" + sys.executable]}
        disabled = {"name": "DISABLED", "value": True}
        self.assertEqual(configured_files([{"command": command, "properties": [router]}]), {suite})
        for properties in ([], [router, disabled], [{"name": "ENVIRONMENT", "value": ["KR_ROUTER="]}]):
            self.assertFalse(configured_files([{"command": command, "properties": properties}]))
        self.assertFalse(configured_files([]))
        ordinary = "tests/python/test_ai_layout_bench.py"
        case = {"command": [sys.executable, str(ROOT / ordinary)]}
        self.assertEqual(configured_files([case]), {ordinary})
        self.assertFalse(configured_files([dict(case, properties=[disabled])]))

    def test_live_scene_needs_router_even_on_posix(self):
        suite = "tests/python/test_live_scene.py"
        test = {"command": [sys.executable, str(ROOT / suite)]}
        self.assertFalse(configured_files([test]))
        test["properties"] = [{"name": "ENVIRONMENT", "value": ["KR_ROUTER=" + sys.executable]}]
        self.assertEqual(configured_files([test]), {suite})

    def test_ctest_must_run_the_whole_suite(self):
        suite = "tests/python/test_region_agreement.py"
        command = [sys.executable, str(ROOT / suite)]
        router = {"name": "ENVIRONMENT", "value": ["KR_ROUTER=" + sys.executable]}
        for args in ([], ["RegionAgreement.test_frozen_files_sha256"], ["-k", "frozen"]):
            with self.subTest(args=args):
                test = {"command": command + args, "properties": [router]}
                self.assertEqual(configured_files([test]), set() if args else {suite})

    def test_native_board_suite_takes_the_fixture_instead_of_a_selector(self):
        suite = "tests/python/test_native_board_checks.py"
        command = [sys.executable, str(ROOT / suite)]
        for name in ("fuzz_kicad_pcb", "fuzz_kicad_pcb.exe"):
            self.assertEqual(configured_files([{"command": [*command, name]}]), {suite})
        self.assertFalse(configured_files([{"command": command}]))
        self.assertFalse(configured_files([{"command": [*command, "SomeCase.test_one"]}]))

    def test_every_suite_runs(self):
        suites = {file.relative_to(ROOT).as_posix(): file.read_text(encoding="utf-8")
                  for file in (ROOT / "tests/python").glob("test_*.py")}
        ctest = ctest_files(*(file.read_text(encoding="utf-8") for file in
                              (ROOT / "CMakeLists.txt", ROOT / "tests/CMakeLists.txt")))
        # The GPU variant suite is registered only with the optional emulated engines.
        if os.environ.get("KR_CTEST_BUILD"):
            active = active_ctest_files(os.environ["KR_CTEST_BUILD"])
            self.assertEqual(sorted(ctest - active - {"tests/python/test_native_gpu_variants.py"}), [],
                             "missing or disabled CTest suite or missing router fixture")
        workflows = ROOT / ".github/workflows"
        scheduled, live, runs_ctest = workflow_files((workflows / "ci.yml").read_text(encoding="utf-8"))
        self.assertTrue(runs_ctest, "build-test must run CTest including Python")
        guard = Path(__file__).resolve().relative_to(ROOT).as_posix()
        self.assertIn(guard, scheduled, "keep the guard independent of CTest")
        self.assertIn(guard, ctest, "run the guard locally too")
        for file in workflows.iterdir():
            if file.name != "ci.yml" and file.suffix in (".yml", ".yaml"):
                scheduled.update(workflow_files(file.read_text(encoding="utf-8"))[0])
        required = {path for path, source in suites.items()
                    if re.search(r"""environ\.get\(["']KR_REQUIRE_LIVE["']""", source) or
                    (path not in CTEST_SKIPS and re.search(r"\.(skipUnless|skipIf|skipTest|SkipTest)\(", source))}
        with self.subTest(job="any"):
            self.assertEqual(sorted(suites.keys() - scheduled - ctest), [], "no workflow or CTest command")
        with self.subTest(job="kicad-roundtrip"):
            self.assertEqual(sorted(required - live), [], "missing live run with KR_REQUIRE_LIVE=1")
        for path, reason in CTEST_SKIPS.items():
            self.assertTrue(reason.strip(), path)
            self.assertIn(path, suites)
            self.assertIn(path, ctest)

    def test_coverage_includes_the_headless_tests_and_gui_executable(self):
        ci = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        job = ci.split("\n  coverage:\n", 1)[1].split("\n  sanitizers:\n", 1)[0]
        for dependency in ("libglfw3-dev", "libgl-dev", "-DKR_BUILD_GUI=ON", "-DKR_COVERAGE=ON"):
            self.assertIn(dependency, job)
        run = job.index("(cd tests/fixtures && ../../build/tests/kr_gui_tests)")
        self.assertLess(job.index("export LLVM_PROFILE_FILE"), run)
        self.assertLess(job.index("unset DISPLAY WAYLAND_DISPLAY"), run)
        self.assertIn("build/hyperroute-gui --version", job)
        objects = job.split("objects=(", 1)[1].split(")", 1)[0].split()
        for target in ("build/tests/kr_tests", "build/hyperroute", "build/tests/kr_gui_tests", "build/hyperroute-gui"):
            self.assertIn(target, objects)
        self.assertIn('report "${objects[@]}"', job)
        self.assertIn('export --summary-only "${objects[@]}"', job)

    def test_coverage_rejects_missing_or_unexecuted_gui_code_and_totals_below_90(self):
        ci = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        script = textwrap.dedent(ci.split("python3 - build/coverage-summary.json <<'PY'\n", 1)[1]
                                 .split("\n          PY", 1)[0])
        with tempfile.TemporaryDirectory() as d:
            summary = Path(d, "summary.json")

            def check(percent=90, covered=1, omit=None):
                files = [{"filename": str(path), "summary": {"lines": {"covered": covered}}}
                         for path in (ROOT / "src").glob("gui_*.cpp") if path.name != omit]
                lines = {"count": 100, "covered": percent, "percent": percent}
                summary.write_text(json.dumps({"data": [{"files": files, "totals": {"lines": lines}}]}))
                return subprocess.run([sys.executable, "-", str(summary)], input=script, cwd=ROOT,
                                      capture_output=True, text=True)

            result = check()
            self.assertEqual(result.returncode, 0, result.stderr)
            for result, reason in ((check(89), "below 90%"), (check(covered=0), "gui_app.cpp"),
                                   (check(omit="gui_main.cpp"), "gui_main.cpp")):
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(reason, result.stderr)

    def test_quality_clang_tidy_configures_gui_and_prepares_compile_db(self):
        quality = (ROOT / ".github/workflows/quality.yml").read_text(encoding="utf-8")
        job = quality.split("\n  clang-tidy:\n", 1)[1].split("\n  hardened:\n", 1)[0]
        self.assertIn("libglfw3-dev", job)
        self.assertIn("libgl-dev", job)
        self.assertIn("-DKR_BUILD_GUI=ON", job)
        self.assertIn("python3 tools/clang_tidy_db.py", job)
        self.assertIn("gui=(src/gui_*.cpp)", job)
        self.assertIn('--out build/clang-tidy/compile_commands.json -- "${gui[@]}" "${files[@]}"', job)
        self.assertIn("clang-tidy-18 -p build/clang-tidy --warnings-as-errors='*' \"${gui[@]}\"", job)
        self.assertIn('clang-tidy-18 -p build/clang-tidy "${files[@]}"', job)
        self.assertNotIn("-checks=-*", job)
        self.assertIn("'src/*.hpp'", job)
        self.assertIn("'tests/*.hpp'", job)
        tests_cmake = (ROOT / "tests/CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn(
            "target_include_directories(kr_tests PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})",
            tests_cmake,
        )


if __name__ == "__main__":
    unittest.main()
