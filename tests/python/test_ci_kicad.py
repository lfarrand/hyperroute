# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The workflows install KiCad from the package store, one pinned release (no KiCad needed).

The KiCad PPA's download server fails for minutes at a time and serves only the newest release, so
the jobs that need KiCad take it from lfarrand/kicad-packages instead. This fails when a workflow
goes back to the PPA, when the two workflows name different KiCad versions or different commits of
the action, when the action is not pinned by commit, or when the version is not the one the
regression baselines were set with.
"""
import os
import re
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
WORKFLOWS = os.path.join(ROOT, ".github", "workflows")
KICAD_JOBS = ["ci.yml", "planner-gate.yml", "incremental-gate.yml"]

USES = re.compile(r"^\s*uses:\s*lfarrand/kicad-packages@(\S+)\s*\n\s*with:\s*\n\s*version:\s*(\S+)\s*\n"
                  r"\s*packages:\s*(.+?)\s*$", re.M)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def code(text):
    """The text without its comment lines: a comment may name the PPA, a step may not use it."""
    return "\n".join(line for line in text.splitlines() if not line.lstrip().startswith("#"))


def installs(text):
    """[(commit, version as written, packages)] of every use of the package store's action"""
    return USES.findall(text)


class Parsing(unittest.TestCase):
    def test_installs(self):
        text = ("      - uses: actions/checkout@v5\n      - name: Install KiCad 10\n        # why\n"
                "        uses: lfarrand/kicad-packages@abc\n        with:\n          version: \"1.2.3\"\n"
                "          packages: kicad kicad-demos\n")
        self.assertEqual(installs(text), [("abc", '"1.2.3"', "kicad kicad-demos")])
        self.assertEqual(installs("      - uses: actions/checkout@v5\n"), [])

    def test_code_drops_comment_lines_only(self):
        self.assertEqual(code("a: 1\n  # ppa:kicad\nrun: x # kept"), "a: 1\nrun: x # kept")


class ThisRepository(unittest.TestCase):
    def setUp(self):
        self.texts = {name: read(os.path.join(WORKFLOWS, name)) for name in KICAD_JOBS}

    def test_each_kicad_workflow_installs_once_from_the_store(self):
        for name, text in self.texts.items():
            found = installs(text)
            self.assertEqual(len(found), 1, name)
            self.assertEqual(found[0][2], "kicad kicad-demos", name)
            self.assertEqual(code(text).count("name: Install KiCad"), 1, name)

    def test_one_version_and_one_commit_everywhere(self):
        found = [installs(text)[0] for text in self.texts.values()]
        self.assertEqual(len({(ref, version) for ref, version, _ in found}), 1)
        ref, version, _ = found[0]
        self.assertRegex(ref, r"^[0-9a-f]{40}$")              # a commit, not a branch or a tag
        self.assertRegex(version, r'^"\d+\.\d+\.\d+"$')        # exact, and quoted so YAML keeps it a string

    def test_the_version_is_the_one_the_baselines_were_set_with(self):
        version = installs(self.texts["ci.yml"])[0][1].strip('"')
        self.assertIn("KiCad %s" % version, read(os.path.join(ROOT, "tools", "ci_regression.py")))

    def test_no_workflow_uses_the_ppa(self):
        for name in sorted(os.listdir(WORKFLOWS)):
            text = code(read(os.path.join(WORKFLOWS, name)))
            self.assertNotIn("add-apt-repository", text, name)
            self.assertNotIn("ppa:", text, name)
            self.assertIsNone(re.search(r"apt-get[^\n]*install[^\n]*\bkicad", text), name)


if __name__ == "__main__":
    unittest.main()
