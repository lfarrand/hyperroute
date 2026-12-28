# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Test the local history report with real Git objects."""
from contextlib import redirect_stdout
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import git_history_trace as tool


PCB = "test.kicad_pcb"
ROOT = "test.kicad_sch"
CHILD = "sub/same.kicad_sch"
BOARD = """(kicad_pcb (version 20260101)
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
  (gr_rect (start 0 0) (end 20 20) (layer "Edge.Cuts"))
  (net 1 "A") (net 2 "B")
  (segment (start 1 1) (end 5 1) (width 0.2) (layer "F.Cu") (net 1)))"""
NARROW = BOARD.replace("width 0.2", "width 0.1")
SCHEMATIC = """(kicad_sch (uuid ab) (paper "A4")
  (sheet_instances (path "/" (page "1")))
  (sheet (uuid c) (property "Sheetfile" "sub/same.kicad_sch")
    (instances (project "test" (path "/ab" (page "2")))))
  (sheet (uuid d) (property "Sheetfile" "sub/same.kicad_sch")
    (instances (project "test" (path "/ab" (page "3"))))))"""
SHARED = """(kicad_sch (uuid ee) (paper "A4")
  (symbol (uuid a) (instances (project "test"
     (path "/ab/c" (reference "R1") (unit 1))
     (path "/ab/d" (reference "R2") (unit 1))))))"""


class Trace(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)
        self.repo = self.home / "source"
        self.repo.mkdir()
        self.cache = self.home / "cache"
        self.views = self.home / "views"
        self.git("init", "-q", "-b", "main")
        self.first = self.commit()

    def git(self, *args):
        env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        env.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1", GIT_ALLOW_PROTOCOL="")
        return subprocess.check_output(
            ["git", "-c", "user.name=Lee Farrand", "-c", "user.email=lee@leefarrand.com",
             "-c", "core.autocrlf=false", *args], cwd=self.repo, env=env,
            stderr=subprocess.STDOUT).decode().strip()

    def commit(self, board=BOARD, **files):
        for name, text in {PCB: board, **files}.items():
            path = self.repo / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(text.encode())
        self.git("add", "-A")
        self.git("commit", "-qm", "Record the design", "--allow-empty")
        return self.git("rev-parse", "HEAD")

    def trace(self, start=None, **options):
        return tool.trace(self.repo, start or self.first, "HEAD", PCB, net="A", **options)

    def test_reversal_and_separate_comparisons(self):
        mid = self.commit(NARROW)
        last = self.commit()
        times = {f: f.stat().st_mtime_ns for f in self.repo.rglob("*") if f.is_file()}
        report = self.trace(view_dir=self.views, pairs=[1, 2])
        self.assertEqual(times, {f: f.stat().st_mtime_ns for f in self.repo.rglob("*") if f.is_file()})
        self.assertEqual(report["gaps"], [])
        self.assertEqual(report["first_change"], mid)
        self.assertEqual([p["after"] for p in report["pairs"]], [mid, last])
        self.assertEqual([p["status"] for p in report["pairs"]], ["changed", "reversal"])
        for pair, a, b in zip(report["pairs"], (BOARD, NARROW), (NARROW, BOARD)):
            _, diff = tool.vr.compute_board_diff(tool.vr.parse_kicad_pcb(a), tool.vr.parse_kicad_pcb(b))
            self.assertEqual(pair["changes"], diff["net_changes"]["A"])
        page = (self.views / "1.html").read_text(encoding="utf-8")
        self.assertIn('href="2.html"', page)
        self.assertIn("frame === D.frame", page)
        self.assertIn("window.__hrInteractiveDiff", page)

    def test_instances_and_lazy_pictures(self):
        first = self.commit(**{ROOT: SCHEMATIC, CHILD: SHARED})
        last = self.commit(**{CHILD: SHARED.replace("R2", "R9")})

        def trace(sheet, **options):
            return tool.trace(self.repo, first, last, ROOT, sheet=sheet, cache=self.cache, **options)

        def plot(cli, path, page):
            self.assertEqual(path.read_bytes(), SCHEMATIC.encode())
            self.assertFalse((path.parent / PCB).exists())
            return ET.Element("svg", page=page)

        with patch.object(tool.plots, "export", side_effect=plot) as export:
            self.assertEqual(trace("/ab/c")["pairs"][0]["status"], "unchanged")
            self.assertEqual(trace("/ab/d")["first_change"], last)
            self.assertEqual(len(list(self.cache.glob("*.json"))), 2)
            export.assert_not_called()
            pages = []
            for name in ("c", "d"):
                result = trace("/ab/" + name, view_dir=self.views, pairs=[1])
                self.assertEqual(result["gaps"], [])
                page = (self.views / "1.html").read_text(encoding="utf-8")
                self.assertIn("data:image/svg+xml;base64,", page)
                pages.append(page.split("base64,")[1].split('"')[0])
            self.assertNotEqual(*pages)
            self.assertEqual([c.args[2] for c in export.call_args_list], ["2", "2", "3", "3"])
        self.assertIn("Missing", trace("/ab/e")["gaps"][0])
        self.assertIn("Schematic changed", self.trace(first)["gaps"][0])

    def test_sheet_identity_and_frame(self):
        first = self.commit(**{ROOT: SCHEMATIC, CHILD: SHARED})
        self.commit(**{CHILD: SHARED.replace("A4", "A3")})
        self.commit(**{ROOT: SCHEMATIC.replace('(page "3")', '(page "2")')})
        self.commit(**{ROOT: SCHEMATIC.replace("sub/", "../")})
        result = tool.trace(self.repo, first, "HEAD", ROOT, sheet="/ab/d")
        self.assertTrue(result["pairs"][0]["frame_changed"])
        self.assertIn("Frame changed", result["gaps"][0])
        self.assertIn("Ambiguous", result["gaps"][1])
        self.assertIn("Invalid design path", result["gaps"][2])

    def test_sheet_symbol_changes_in_parent(self):
        first = self.commit(**{ROOT: SCHEMATIC, CHILD: SHARED})
        last = self.commit(**{ROOT: SCHEMATIC.replace("(uuid d)", "(uuid d) (at 20 10)")})
        for path, change in (("/ab/c", None), ("/ab/d", last)):
            result = tool.trace(self.repo, first, last, ROOT, sheet=path)
            self.assertEqual(result["gaps"], [])
            self.assertEqual(result["first_change"], change)

    def test_frame_and_rules_on_board(self):
        wide = BOARD.replace("end 20 20", "end 30 20")
        self.commit(wide)
        self.commit(wide.replace("(net 1", "(setup (pad_to_mask_clearance 0.02)) (net 1", 1))
        result = self.trace(view_dir=self.views, pairs=[1])
        self.assertEqual([p["status"] for p in result["pairs"]], ["gap", "gap"])
        self.assertIn("Board rules", result["gaps"][-1])
        page = (self.views / "1.html").read_text(encoding="utf-8")
        self.assertLess(page.index("frame changed"), page.index("<iframe"))
        self.assertEqual(page.count("<iframe"), 2)

    def test_first_parent_and_merge(self):
        self.git("switch", "-qc", "side")
        side = self.commit(NARROW)
        self.git("switch", "-q", "main")
        left = self.commit(**{"readme": "A"})
        self.git("merge", "-q", "--no-ff", "-m", "Add the width change", "side")
        result = self.trace()
        self.assertEqual(len(result["pairs"]), 2)
        merge = result["commits"][-1]
        self.assertTrue(merge["merge"])
        self.assertEqual(merge["parents"], [left, side])
        self.assertEqual(merge["followed"], left)
        self.assertEqual(result["first_change"], merge["commit"])
        self.assertIn("first-parent", self.trace(side)["gaps"][0])

    def test_rename_lfs_ambiguous_and_dirty(self):
        self.git("mv", PCB, "new.kicad_pcb")
        self.git("commit", "-qm", "Move the board")
        self.commit("version https://git-lfs.github.com/spec/v1\noid sha256:" + "0"*64 + "\nsize 10")
        self.commit(BOARD.replace('2 "B"', '2 "A"'))
        self.commit()
        self.commit(NARROW)
        result = self.trace()
        self.assertIsNone(result["first_change"])
        self.assertIn("new.kicad_pcb", result["gaps"][0])
        self.assertEqual([p["status"] for p in result["pairs"]], ["gap"]*4 + ["changed"])
        for gap, word in zip(result["gaps"], ["renamed", "LFS", "ambiguous"]):
            self.assertIn(word, gap)
        (self.repo / "untracked").touch()
        self.assertIn("Dirty", self.trace()["gaps"][0])
        self.git("add", "untracked")
        self.assertIn("Dirty", self.trace()["gaps"][0])

    def test_no_external_filter_or_checkout(self):
        self.commit(NARROW, **{".gitattributes": "*.kicad_pcb filter=mark\n"})
        self.git("config", "filter.mark.clean", "touch filter-ran && cat")
        self.git("config", "filter.mark.required", "true")
        (self.repo / PCB).write_bytes(BOARD.encode() + b"\n")
        result = self.trace()
        self.assertIn("Dirty", result["gaps"][0])
        self.assertFalse((self.repo / "filter-ran").exists())
        self.assertEqual((self.repo / PCB).read_bytes(), BOARD.encode() + b"\n")

    def test_missing_blob_does_not_use_cache(self):
        self.commit(NARROW)
        blob = self.git("rev-parse", "HEAD:" + PCB)
        self.commit()
        self.assertFalse(self.trace(cache=self.cache)["gaps"])
        file = self.repo / ".git" / "objects" / blob[:2] / blob[2:]
        file.chmod(0o600)
        file.unlink()
        result = self.trace(cache=self.cache)
        self.assertIn(blob, result["gaps"][0])
        self.assertEqual([p["status"] for p in result["pairs"]], ["gap", "gap"])

    def test_rules_and_invalid_cache(self):
        first = self.commit(**{"test.kicad_pro": "{}"})
        self.commit(**{"test.kicad_pro": '{"width":1}'})
        expected = self.trace(first)
        self.assertIn("Project rules", expected["gaps"][0])
        self.assertEqual(expected["pairs"][0]["status"], "gap")
        self.trace(first, cache=self.cache)
        file, = self.cache.glob("*.json")
        original = file.read_bytes()
        file.write_bytes(original[:20])
        with patch.object(tool.os, "replace", side_effect=OSError("Write interrupted")):
            self.assertIn("Write interrupted", self.trace(first, cache=self.cache)["gaps"][0])
        self.assertEqual(file.read_bytes(), original[:20])
        self.assertEqual(self.trace(first, cache=self.cache), expected)
        file.write_bytes(original.replace(b"Project", b"Unknown"))
        self.assertEqual(self.trace(first, cache=self.cache), expected)
        self.assertEqual(file.read_bytes(), original)

    def test_limits_and_cli(self):
        self.commit(NARROW)
        for options in (dict(cache=self.repo / "data"), dict(view_dir=self.repo, pairs=[1]),
                        dict(pairs=[2]), dict(pairs=[1])):
            with self.assertRaises(ValueError):
                self.trace(**options)
        self.assertTrue(self.trace(max_revisions=0)["gaps"])
        with self.assertRaises(ValueError):
            tool.trace(self.repo, self.first, "HEAD", ROOT, sheet="c")
        out = io.StringIO()
        with redirect_stdout(out):
            self.assertEqual(tool.main([str(self.repo), self.first, "HEAD", PCB, "--net", "A"]), 0)
        self.assertEqual(json.loads(out.getvalue()), self.trace())

    def test_hundred_commits(self):
        # Use commit-tree to make a real chain without 99 work tree updates.
        other = self.commit(NARROW)
        last = other
        for i in range(2, 100):
            tree = other if i % 2 else self.first
            last = self.git("commit-tree", tree + "^{tree}", "-p", last, "-m", str(i))
        self.git("update-ref", "HEAD", last)
        expected = self.trace()
        self.assertEqual(expected["gaps"], [])
        self.assertEqual(expected["comparisons"], 99)
        self.assertEqual(len(expected["pairs"]), 99)
        self.assertTrue(all(p["changes"] for p in expected["pairs"]))
        self.assertEqual(expected["bytes"], 50 * (len(BOARD) + len(NARROW)))
        self.assertEqual(expected, self.trace(cache=self.cache))
        with patch.object(tool, "compare", side_effect=AssertionError("Cache miss")):
            self.assertEqual(expected, self.trace(cache=self.cache))
        self.assertIn("Revision limit", self.trace(max_revisions=99)["gaps"][0])
        small = self.trace(max_bytes=expected["bytes"] - 1, cache=self.cache)
        self.assertIn("Byte limit", small["gaps"][0])
        self.assertEqual(small["pairs"][-1]["status"], "gap")


if __name__ == "__main__":
    unittest.main()
