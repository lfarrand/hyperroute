# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/check_options.py and tools/check_version.py, and both checks run on this
repository (no KiCad needed)."""
import io
import os
import sys
import tempfile
import unittest
import unittest.mock
from contextlib import redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import check_options as co  # noqa: E402
import check_version as cv  # noqa: E402

CLI = r'''
const char* kUsage = "hyperroute " KR_VERSION R"( - test
Usage:
  hyperroute --input board.dsn --output board.ses [options]
  --grid-um N   pitch; a fine-pitch part, see docs/ARCHITECTURE.md
  --escape-planner  on; --no-escape-planner turns it off
  -v, --verbose  chatty
)";
int run(std::string a) {
    if (a == "-v" || a == "--verbose") {}
    else if (a == "--input" || a == "--output") {}
    else if (a == "--grid-um") {}
    else if (a == "--escape-planner") {} else if (a == "--no-escape-planner") {}
}
'''

README = """Intro mentioning --not-an-option in prose.

| Option | Default | Meaning |
|---|---|---|
| `--input FILE` | | in |
| `--output FILE` | | out; `--report` named in the meaning column is ignored |
| `--grid-um N` | auto | pitch |
| `--escape-planner`, `--no-escape-planner` | off | planner |
| `-v`, `--verbose` | | chatty |

| Other table | x |
|---|---|
| `--elsewhere` | not read |
"""


def run_main(mod, argv, **kw):
    buf = io.StringIO()
    with redirect_stdout(buf):
        code = mod.main(argv, **kw)
    return code, buf.getvalue()


class OptionParsing(unittest.TestCase):
    def test_parsed_options(self):
        self.assertEqual(co.parsed_options(CLI), {"-v", "--verbose", "--input", "--output", "--grid-um",
                                                  "--escape-planner", "--no-escape-planner"})

    def test_usage_text_joins_the_literals_without_the_macro(self):
        text = co.usage_text(CLI)
        self.assertTrue(text.startswith("hyperroute  - test"))
        self.assertIn("--no-escape-planner turns it off", text)

    def test_usage_options_skip_words_and_paths(self):
        self.assertEqual(co.usage_options(CLI), {"--input", "--output", "--grid-um", "--escape-planner",
                                                 "--no-escape-planner", "-v", "--verbose"})

    def test_usage_missing(self):
        self.assertIsNone(co.usage_text("int main() {}"))
        self.assertIsNone(co.usage_options("int main() {}"))

    def test_readme_reads_only_the_first_cell_of_the_option_table(self):
        self.assertEqual(co.readme_options(README), {"--input", "--output", "--grid-um", "--escape-planner",
                                                     "--no-escape-planner", "-v", "--verbose"})

    def test_readme_without_table(self):
        self.assertIsNone(co.readme_options("no table here"))

    def test_no_differences(self):
        p = co.parsed_options(CLI)
        self.assertEqual(co.differences(p, co.usage_options(CLI), co.readme_options(README)), [])

    def test_differences_both_directions(self):
        out = co.differences({"--a", "--b"}, {"--a", "--c"}, {"--b"})
        self.assertIn("--b is parsed by src/cli.cpp but missing from the usage text", out)
        self.assertIn("--c is in the usage text but src/cli.cpp doesn't parse it", out)
        self.assertIn("--a is parsed by src/cli.cpp but missing from README.md's option table", out)
        self.assertEqual(len(out), 3)

    def test_differences_missing_sources(self):
        self.assertEqual(co.differences(set(), None, None),
                         ["no kUsage text found in src/cli.cpp", "no '| Option |' table found in README.md"])

    def test_main_on_a_tree(self):
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "src"))
            with open(os.path.join(d, "src", "cli.cpp"), "w") as f:
                f.write(CLI)
            with open(os.path.join(d, "README.md"), "w") as f:
                f.write(README)
            self.assertEqual(run_main(co, ["--root", d]), (0, "7 options, all in the usage text and README.md\n"))
            with open(os.path.join(d, "README.md"), "w") as f:
                f.write(README.replace("| `--grid-um N` | auto | pitch |\n", ""))
            code, out = run_main(co, ["--root", d])
            self.assertEqual(code, 1)
            self.assertIn("FAIL: --grid-um is parsed by src/cli.cpp but missing from README.md's option table", out)

    def test_main_bad_command_line(self):
        with redirect_stdout(io.StringIO()), unittest.mock.patch("sys.stderr", io.StringIO()):
            self.assertEqual(co.main(["--nope"]), 64)

    def test_this_repository(self):
        code, out = run_main(co, [])
        self.assertEqual(code, 0, out)


class VersionParsing(unittest.TestCase):
    def test_cmake_version(self):
        self.assertEqual(cv.cmake_version('project(x VERSION 1.2.3 LANGUAGES CXX)'), "1.2.3")
        self.assertEqual(cv.cmake_version('PROJECT(x\n  VERSION 0.10\n  DESCRIPTION "a (b)")'), "0.10")
        self.assertIsNone(cv.cmake_version("project(x LANGUAGES CXX)"))
        self.assertIsNone(cv.cmake_version("cmake_minimum_required(VERSION 3.20)"))

    def test_tag_problem(self):
        self.assertIsNone(cv.tag_problem("v0.2.0", "0.2.0"))
        self.assertIn("does not match", cv.tag_problem("v0.2.1", "0.2.0"))
        self.assertIn("does not match", cv.tag_problem("0.2.0", "0.2.0"))   # no "v"
        self.assertIn("does not match", cv.tag_problem("v0.2.0-rc1", "0.2.0"))
        self.assertEqual(cv.tag_problem("", "0.2.0"), "no tag given")
        self.assertEqual(cv.tag_problem(None, "0.2.0"), "no tag given")

    def test_spelled_out(self):
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "src"))
            files = {"a.cpp": 'x = "1.2.3";', "b.cpp": 'x = "11.2.3"; y = "1.2.34";', "c.txt": "1.2.3",
                     "d.hpp.in": "#define V \"1.2.3\""}
            for name, text in files.items():
                with open(os.path.join(d, "src", name), "w") as f:
                    f.write(text)
            self.assertEqual(cv.spelled_out("1.2.3", d, dirs=("src", "missing")), ["src/a.cpp"])

    def _tree(self, d, version="1.2.3", source='#include "kr/version.hpp"'):
        os.makedirs(os.path.join(d, "src"))
        with open(os.path.join(d, "CMakeLists.txt"), "w") as f:
            f.write("project(t VERSION %s)" % version if version else "project(t)")
        with open(os.path.join(d, "src", "cli.cpp"), "w") as f:
            f.write(source)

    def test_main(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            self.assertEqual(run_main(cv, [], root=d), (0, "1.2.3\n"))
            self.assertEqual(run_main(cv, ["--tag", "v1.2.3", "--sources"], root=d), (0, "1.2.3\n"))
            code, out = run_main(cv, ["--tag", "v1.2.4"], root=d)
            self.assertEqual(code, 1)
            self.assertIn("FAIL: tag v1.2.4 does not match the version 1.2.3", out)

    def test_main_sources(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d, source='out << "hyperroute 1.2.3";')
            code, out = run_main(cv, ["--sources"], root=d)
            self.assertEqual(code, 1)
            self.assertIn("FAIL: src/cli.cpp spells out the version 1.2.3", out)

    def test_main_no_version(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d, version=None)
            code, out = run_main(cv, [], root=d)
            self.assertEqual(code, 1)
            self.assertIn("no project(... VERSION x.y.z)", out)

    def test_main_bad_command_line(self):
        with redirect_stdout(io.StringIO()), unittest.mock.patch("sys.stderr", io.StringIO()):
            self.assertEqual(cv.main(["--nope"]), 64)
            self.assertEqual(cv.main(["--help"]), 0)

    def test_this_repository(self):
        code, out = run_main(cv, ["--sources"])
        self.assertEqual(code, 0, out)


if __name__ == "__main__":
    unittest.main()
