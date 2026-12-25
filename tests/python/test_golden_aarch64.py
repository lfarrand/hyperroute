# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Verify the Linux aarch64 golden-session CI job and build configuration (plan item 317)."""
import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)
import test_briefs  # noqa: E402


def read(rel):
    with open(os.path.join(ROOT, *rel.split("/")), encoding="utf-8") as f:
        return f.read()


def code(text):
    """Drop comment-only lines so checks inspect active workflow rules."""
    return "\n".join(line for line in text.splitlines() if not line.lstrip().startswith("#"))


def extract_job(workflow_text, job_name):
    """Return the active lines of one job under top-level `jobs:`, or None if absent."""
    active = code(workflow_text)
    in_jobs = False
    collecting = False
    lines = []
    for line in active.splitlines():
        if re.match(r"^jobs:\s*$", line):
            in_jobs = True
            continue
        if in_jobs and line[:1] not in ("", " "):
            break
        if not in_jobs:
            continue
        key = re.match(r"^  ([A-Za-z0-9_-]+):\s*(?:#.*)?$", line)
        if key:
            if collecting:
                break
            if key.group(1) == job_name:
                collecting = True
            continue
        if collecting:
            lines.append(line)
    return "\n".join(lines) if collecting else None


class HelperParsing(unittest.TestCase):
    SAMPLE = (
        "name: ci\n"
        "jobs:\n"
        "  first:\n"
        "    # runs-on: ignored\n"
        "    runs-on: ubuntu-24.04\n"
        "  second:  # inline comment\n"
        "    runs-on: ubuntu-24.04-arm\n"
        "    steps:\n"
        "      - run: echo ok\n"
    )

    def test_extract_job_finds_named_job_and_ignores_comments(self):
        first = extract_job(self.SAMPLE, "first")
        self.assertIsNotNone(first)
        self.assertIn("runs-on: ubuntu-24.04", first)
        self.assertNotIn("ignored", first)
        self.assertNotIn("ubuntu-24.04-arm", first)

        second = extract_job(self.SAMPLE, "second")
        self.assertIsNotNone(second)
        self.assertIn("runs-on: ubuntu-24.04-arm", second)
        self.assertIn("echo ok", second)

        self.assertIsNone(extract_job(self.SAMPLE, "missing"))


class GoldenAarch64Workflow(unittest.TestCase):
    def setUp(self):
        self.ci = read(".github/workflows/ci.yml")
        self.job = extract_job(self.ci, "golden-aarch64")
        self.cmake = read("CMakeLists.txt")
        self.agents = read("AGENTS.md")

    def test_ci_defines_golden_aarch64_job_on_native_arm64_runner(self):
        self.assertIsNotNone(self.job, "ci.yml must define a golden-aarch64 job")
        self.assertRegex(self.job, r"(?m)^\s+runs-on:\s*ubuntu-24\.04-arm\s*$")
        self.assertIn('test "$(uname -m)" = "aarch64"', self.job)
        self.assertRegex(self.job, r"(?m)^\s+timeout-minutes:\s*\d+\s*$")

    def test_job_builds_release_werror_and_checks_fp_contract_off(self):
        self.assertIn("-DCMAKE_BUILD_TYPE=Release", self.job)
        self.assertIn("-DKR_WERROR=ON", self.job)
        self.assertIn("-DCMAKE_COMPILE_WARNING_AS_ERROR=ON", self.job)
        self.assertIn('grep -q -- "-ffp-contract=off" build/build.ninja', self.job)
        self.assertIn("cmake --build build", self.job)

    def test_job_runs_golden_and_item220_tests(self):
        self.assertIn('build/tests/kr_tests "[golden],[item220]"', self.job)

    def test_cmake_enforces_fp_contract_off_and_guards_x86_simd(self):
        self.assertIn("target_compile_options(kr_core PUBLIC -ffp-contract=off)", self.cmake)
        self.assertIn('CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|x64)$"', self.cmake)

    def test_agents_names_fourth_platform_without_breaking_required_checks(self):
        self.assertIn("Linux aarch64", self.agents)
        self.assertIn("golden-aarch64", self.agents)
        self.assertEqual(test_briefs.check_problems(self.agents, self.ci), [])
        count, names = test_briefs.required_checks(self.agents)
        self.assertEqual(count, 10)
        self.assertNotIn("golden-aarch64", names)


if __name__ == "__main__":
    unittest.main()
