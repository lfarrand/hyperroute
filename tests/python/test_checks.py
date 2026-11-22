# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/check_options.py, tools/check_version.py and tools/check_release_zip.py,
and the first two run on this repository (no KiCad needed)."""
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
import check_release_zip as cz  # noqa: E402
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


class Done:
    """What subprocess.run returns, as far as check_release_zip reads it."""
    def __init__(self, stdout="hyperroute 1.2.3\n", returncode=0):
        self.stdout, self.returncode = stdout, returncode


class ReleaseZips(unittest.TestCase):
    SOURCES = ["__init__.py", "action.py"]

    def _tree(self, d, version="1.2.3"):
        os.makedirs(os.path.join(d, "kicad_plugin", "hyperroute", "__pycache__"))
        with open(os.path.join(d, "CMakeLists.txt"), "w") as f:
            f.write("project(t VERSION %s)" % version if version else "project(t)")
        for name in self.SOURCES + ["notes.txt"]:
            open(os.path.join(d, "kicad_plugin", "hyperroute", name), "w").close()

    def _zip(self, d, name, members):
        import zipfile
        path = os.path.join(d, name)
        with zipfile.ZipFile(path, "w") as zf:
            for m in members:
                zf.writestr(m, "x")
        return path

    def _good(self, d, platform="linux-x86_64", tag="v1.2.3"):
        return [self._zip(d, "hyperroute-%s-%s.zip" % (tag, platform), cz.expected("cli", platform, self.SOURCES)),
                self._zip(d, "hyperroute-kicad-plugin-%s-%s.zip" % (tag, platform),
                          cz.expected("plugin", platform, self.SOURCES))]

    def test_parse_name(self):
        self.assertEqual(cz.parse_name("dist/hyperroute-v0.2.0-linux-x86_64.zip"), ("cli", "v0.2.0", "linux-x86_64"))
        self.assertEqual(cz.parse_name("hyperroute-kicad-plugin-v0.2.0-macos-arm64.zip"), ("plugin", "v0.2.0", "macos-arm64"))
        for bad in ("hyperroute-0.2.0-linux.zip", "hyperroute-v0.2.0.zip", "other-v0.2.0-linux.zip",
                    "hyperroute-v0.2.0-linux.tar", "hyperroute-kicad-plugin-linux.zip"):
            self.assertIsNone(cz.parse_name(bad), bad)

    def test_expected_contents_differ_by_kind_and_platform(self):
        self.assertEqual(cz.expected("cli", "windows-x86_64", self.SOURCES), ["LICENSE", "NOTICE", "README.md", "hyperroute.exe"])
        plugin = cz.expected("plugin", "macos-arm64", self.SOURCES)
        self.assertEqual(plugin, ["LICENSE", "NOTICE", "hyperroute/__init__.py", "hyperroute/action.py",
                                  "hyperroute/bin/hyperroute", "hyperroute/kicad_roundtrip.py"])
        self.assertNotIn("README.md", plugin)
        self.assertEqual(cz.binary_path("cli", "linux-x86_64"), "hyperroute")
        self.assertEqual(cz.binary_path("plugin", "windows-x86_64"), "hyperroute/bin/hyperroute.exe")

    def test_plugin_sources_are_the_python_files_only(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            self.assertEqual(cz.plugin_sources(d), self.SOURCES)

    def test_ipc_plugin_files_are_part_of_the_plugin_zip(self):
        ipc = ["hr_core.py", "plugin.json", "requirements.txt", "route_24.png"]
        plugin = cz.expected("plugin", "windows-x86_64", self.SOURCES, ipc)
        self.assertEqual([n for n in plugin if n.startswith("hyperroute_ipc/")],
                         ["hyperroute_ipc/bin/hyperroute.exe", "hyperroute_ipc/hr_core.py", "hyperroute_ipc/kicad_roundtrip.py",
                          "hyperroute_ipc/plugin.json", "hyperroute_ipc/requirements.txt", "hyperroute_ipc/route_24.png",
                          "hyperroute_ipc/session_copper.py"])
        self.assertEqual(cz.expected("cli", "linux-x86_64", self.SOURCES, ipc), cz.expected("cli", "linux-x86_64", self.SOURCES))
        old = cz.expected("plugin", "linux-x86_64", self.SOURCES)
        self.assertEqual(cz.content_problems(old, "plugin", "linux-x86_64", self.SOURCES, ipc),
                         ["lacks hyperroute_ipc/bin/hyperroute, hyperroute_ipc/hr_core.py, hyperroute_ipc/kicad_roundtrip.py, "
                          "hyperroute_ipc/plugin.json, hyperroute_ipc/requirements.txt, hyperroute_ipc/route_24.png, "
                          "hyperroute_ipc/session_copper.py"])
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            self.assertEqual(cz.ipc_sources(d), [])
            folder = os.path.join(d, "kicad_plugin", "hyperroute_ipc")
            os.makedirs(os.path.join(folder, "__pycache__"))
            for name in ipc + ["notes.md"]:
                open(os.path.join(folder, name), "w").close()
            self.assertEqual(cz.ipc_sources(d), ipc)
            # main() reads the folder: a zip without the IPC plugin now fails, one with it passes
            zips = self._good(d)
            code, out = run_main(cz, zips, root=d)
            self.assertEqual(code, 1)
            self.assertIn("lacks hyperroute_ipc/bin/hyperroute", out)
            full = [zips[0], self._zip(d, "hyperroute-kicad-plugin-v1.2.3-linux-x86_64.zip",
                                       cz.expected("plugin", "linux-x86_64", self.SOURCES, ipc))]
            self.assertEqual(run_main(cz, full, root=d)[0], 0)

    def test_the_repository_ships_the_ipc_plugin(self):
        names = cz.ipc_sources()
        for want in ("plugin.json", "requirements.txt", "hr_core.py", "hr_bridge.py", "hr_kicad.py", "hr_ui.py",
                     "route_unrouted.py", "route_selected_nets.py", "reroute_selected_parts.py", "explain_unrouted.py"):
            self.assertIn(want, names)
        for shared in cz.IPC_SHARED:
            self.assertTrue(os.path.exists(os.path.join(cz.ROOT, "tools", shared)), shared)

    def test_content_problems(self):
        want = cz.expected("plugin", "linux-x86_64", self.SOURCES)
        self.assertEqual(cz.content_problems(want + ["hyperroute/", "hyperroute/bin/"], "plugin", "linux-x86_64", self.SOURCES), [])
        self.assertEqual(cz.content_problems([n for n in want if n != "NOTICE"], "plugin", "linux-x86_64", self.SOURCES),
                         ["lacks NOTICE"])
        self.assertEqual(cz.content_problems(want + ["README.md"], "plugin", "linux-x86_64", self.SOURCES),
                         ["holds README.md, which a plugin zip should not"])
        # a Windows zip with the Linux binary lacks one name and holds another
        self.assertEqual(len(cz.content_problems(cz.expected("cli", "linux-x86_64", []), "cli", "windows-x86_64", [])), 2)

    def test_reported_version(self):
        self.assertEqual(cz.reported_version("hyperroute 0.1.0\n"), "0.1.0")
        self.assertEqual(cz.reported_version("hyperroute 0.1.0\r\n"), "0.1.0")
        for bad in ("", "0.1.0", "hyperroute", "hyperroute 0.1.0 beta", "usage: hyperroute 0.1.0\nmore"):
            self.assertIsNone(cz.reported_version(bad), bad)

    def test_main_passes_a_complete_set_and_runs_each_binary(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            zips = self._good(d)
            ran = []

            def runner(cmd, **kw):
                ran.append((os.path.basename(cmd[0]), cmd[1], os.access(cmd[0], os.X_OK)))
                return Done()
            self.assertEqual(run_main(cz, zips, root=d),
                             (0, "ok: hyperroute-v1.2.3-linux-x86_64.zip\nok: hyperroute-kicad-plugin-v1.2.3-linux-x86_64.zip\n"))
            self.assertEqual(ran, [])  # nothing is run unless asked
            buf = io.StringIO()
            with redirect_stdout(buf):
                self.assertEqual(cz.main(["--run"] + zips, root=d, runner=runner), 0)
            self.assertEqual(ran, [("hyperroute", "--version", True)] * 2)

    def test_main_reports_every_kind_of_fault(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            cli, plugin = self._good(d)

            def fails(zips, text, **kw):
                buf = io.StringIO()
                with redirect_stdout(buf):
                    code = cz.main(zips, root=d, **kw)
                self.assertEqual(code, 1, buf.getvalue())
                self.assertIn(text, buf.getvalue())
            fails([cli], "FAIL: linux-x86_64 has a cli zip and no plugin zip")
            fails([plugin], "FAIL: linux-x86_64 has a plugin zip and no cli zip")
            fails(self._good(d, tag="v1.2.4"), "tag v1.2.4 does not match the version 1.2.3")
            fails([self._zip(d, "notes.zip", [])], "FAIL: notes.zip is not named")
            readme = self._zip(d, "hyperroute-kicad-plugin-v1.2.3-windows-x86_64.zip",
                               cz.expected("plugin", "windows-x86_64", self.SOURCES) + ["README.md"])
            fails([readme], "holds README.md, which a plugin zip should not")
            broken = os.path.join(d, "hyperroute-v1.2.3-macos-arm64.zip")
            with open(broken, "w") as f:
                f.write("not a zip")
            fails([broken], "cannot be read")
            fails([os.path.join(d, "hyperroute-v1.2.3-gone-x86.zip")], "cannot be read")
            # --run: a binary that reports another version, one that fails, one that will not start
            fails(["--run", cli, plugin], "printed 'hyperroute 9.9.9', not hyperroute 1.2.3",
                  runner=lambda cmd, **kw: Done("hyperroute 9.9.9\n"))
            fails(["--run", cli, plugin], "hyperroute --version exited with 3", runner=lambda cmd, **kw: Done("", 3))

            def no_start(cmd, **kw):
                raise OSError("exec format error")
            fails(["--run", cli, plugin], "could not be run: exec format error", runner=no_start)
            empty = self._zip(d, "hyperroute-v1.2.3-solaris.zip", [])
            fails(["--run", empty], "has no hyperroute to run")

    def test_main_no_version_and_bad_command_line(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d, version=None)
            code, out = run_main(cz, ["x.zip"], root=d)
            self.assertEqual(code, 1)
            self.assertIn("no project(... VERSION x.y.z)", out)
        with redirect_stdout(io.StringIO()), unittest.mock.patch("sys.stderr", io.StringIO()):
            self.assertEqual(cz.main(["--nope"]), 64)
            self.assertEqual(cz.main([]), 64)
            self.assertEqual(cz.main(["--help"]), 0)

    def test_a_real_binary_is_unpacked_and_run(self):
        # The one case with a real process: a script standing in for the router, on POSIX only.
        if os.name != "posix":
            self.skipTest("needs a shell script as the binary")
        import zipfile
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            path = os.path.join(d, "hyperroute-v1.2.3-linux-x86_64.zip")
            with zipfile.ZipFile(path, "w") as zf:
                for m in ("README.md", "LICENSE", "NOTICE"):
                    zf.writestr(m, "x")
                zf.writestr("hyperroute", "#!/bin/sh\necho hyperroute 1.2.3\n")
            self.assertEqual(cz.zip_problems(path, "1.2.3", self.SOURCES, run=True), [])
            self.assertEqual(cz.zip_problems(path, "1.2.4", self.SOURCES, run=True)[-1],
                             "hyperroute --version printed 'hyperroute 1.2.3', not hyperroute 1.2.4")


if __name__ == "__main__":
    unittest.main()
