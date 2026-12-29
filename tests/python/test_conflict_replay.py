# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check offline records. CTest or KR_ROUTER also supplies the live CLI."""

import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import conflict_replay as cr

BOARD = "a" * 64
RULES = "b" * 64
VIA = [0, 20, 20, 0, "via", 2]
TRACK = [0, 20, 20, 1, "track", 2]


def record(*passes):
    return dict(schema="kr.conflicts.v1", board_sha256=BOARD, rules_sha256=RULES,
                truncated=False, last_pass=len(passes),
                passes=[{"pass": i, "cells": cells, "status": "complete"}
                        for i, cells in enumerate(passes, 1) if cells is not None])


class ConflictReplayTests(unittest.TestCase):
    def test_move_clear_recur(self):
        back = [1, *TRACK[1:]]
        more = [*VIA[:-1], 3]
        data = record([TRACK, VIA], [back, more], [], [], [VIA])
        result = cr.replay(data, BOARD, RULES)
        first, move, empty, still_empty, again = result["steps"]
        self.assertEqual(first["counts"], dict(new=2, persistent=0, cleared=0))
        self.assertEqual(move["counts"], dict(new=1, persistent=1, cleared=1))
        self.assertEqual([(r["layer"], r["kind"], r["change"], r["before"], r["after"])
                          for r in move["cells"]],
                         [(0, "via", "persistent", 2, 3), (0, "track", "cleared", 2, 0),
                          (1, "track", "new", 0, 2)])
        self.assertEqual(empty["count"], 0)
        self.assertEqual(empty["counts"]["cleared"], 2)
        self.assertEqual(still_empty["cells"], [])
        self.assertEqual(again["counts"]["new"], 1)
        data["passes"].reverse()
        data["passes"][-1]["cells"].reverse()
        self.assertEqual(result, cr.replay(data))

    def test_missing_and_truncated_passes_break_the_comparison(self):
        ambiguous = cr.replay(dict(record([VIA], []), truncated=True))
        self.assertTrue(all(step["counts"] is None for step in ambiguous["steps"]))
        for state in (None, "missing_data", "truncated"):
            data = record([VIA], [TRACK] if state else None, [VIA], [])
            if state:
                data["passes"][1]["status"] = state
            result = cr.replay(data)
            _, gap, after, clear = result["steps"]
            self.assertIsNone(gap["count"])
            for step in (gap, after):
                self.assertEqual(step["status"], "missing_data")
                self.assertIsNone(step["counts"])
                self.assertTrue(all(c["change"] == "missing_data" for c in step["cells"]))
            self.assertEqual(after["count"], 1)
            self.assertEqual(clear["counts"]["cleared"], 1)
            page = "".join(cr.html_report(result))
            self.assertIn("missing_data", page)
            self.assertEqual("The record is truncated." in page, state == "truncated")

    def test_large_pass_gap_has_a_bounded_range(self):
        with patch.object(cr, "MAX_PASSES", 2):
            data = record([VIA], [])
            data["last_pass"] = 2000000000
            result = cr.replay(data)
            self.assertEqual(len(result["steps"]), 3)
            self.assertIn("Pass 3 to 2000000000", "".join(cr.html_report(result)))
            self.assertEqual(result["steps"][-1]["status"], "missing_data")

    def test_invalid_or_different_inputs(self):
        for board, rules in ((RULES, RULES), (BOARD, BOARD)):
            with self.assertRaisesRegex(ValueError, "do not agree"):
                cr.replay(record(), board, rules)
        for data in ({}, dict(record(), board_sha256="<html>"), dict(record(), last_pass=-1),
                     dict(record(), passes=[None]), dict(record([VIA]), last_pass=0),
                     record([VIA, VIA]), record([[0, 1, 2, True, "via", 1]]),
                     record([[0, 1, 2, 3, "wire", 1]]), record([[0, 1, 2, 3, "via", 0]])):
            with self.assertRaises(ValueError):
                cr.replay(data)
        with patch.object(cr, "MAX_CELLS", 1), self.assertRaises(ValueError):
            cr.replay(record([TRACK], [VIA]))
        self.assertIn("No passes", "".join(cr.html_report(cr.replay(record()))))

    def test_files_navigation_and_refusal(self):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            src, page, out = (folder / f for f in ("record.json", "review.html", "diff.json"))
            src.write_text(json.dumps(record([TRACK, VIA], [])), encoding="utf-8")
            args = [str(src), "--board-sha256", BOARD, "--rules-sha256", RULES]
            cr.main([*args, "--html", str(page), "--json", str(out)])
            with contextlib.redirect_stdout(io.StringIO()) as stdout:
                cr.main(args)
            self.assertEqual(out.read_text(encoding="utf-8"), stdout.getvalue())
            html = page.read_text(encoding="utf-8")
            for text in ('href="#p2"', 'href="#p1"', '<svg role="img"', "<desc>", "<caption>",
                         "<circle", "<rect", "cleared 2", BOARD, RULES):
                self.assertIn(text, html)
            self.assertNotIn("<script", html)
            for target in (str(src), str(folder / "bad.ses")):
                with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    cr.main([*args, "--json", target])
            self.assertFalse((folder / "bad.ses").exists())
            with patch.object(cr, "MAX_BYTES", 1), contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                cr.main(args)


def check_cli(router):
    source = Path(__file__).resolve().parents[1] / "fixtures/bypass/alternate.dsn"
    with tempfile.TemporaryDirectory() as work:
        folder = Path(work)
        capture = folder / "衝突.json"
        report = folder / "route.json"
        session = folder / "board.ses"
        args = [router, "--input", source, "--output", session, "--report", report, "--threads", "1"]
        subprocess.run(args, check=True, capture_output=True)
        original = session.read_bytes()
        expansions = json.loads(report.read_bytes())["expansions"]
        subprocess.run([*args, "--conflict-replay", capture], check=True, capture_output=True)
        case = unittest.TestCase()
        case.assertEqual(original, session.read_bytes())
        case.assertEqual(expansions, json.loads(report.read_bytes())["expansions"])
        data = json.loads(capture.read_bytes())
        board = hashlib.sha256(source.read_bytes()).hexdigest()
        case.assertEqual(data["board_sha256"], board)
        case.assertFalse(data["truncated"])
        diff = folder / "diff.json"
        cr.main([str(capture), "--board-sha256", board, "--rules-sha256", data["rules_sha256"],
                 "--json", str(diff)])
        steps = json.loads(diff.read_bytes())["steps"]
        case.assertGreater(len(steps), 1)
        case.assertGreater(steps[0]["count"], 0)
        case.assertEqual(steps[-1]["count"], 0)
        for frame, step in zip(data["passes"], steps, strict=True):
            case.assertEqual(step["source"], "complete")
            rows = [[r[k] for k in ("layer", "x", "y", "net", "kind", "after")]
                    for r in step["cells"] if r["after"]]
            case.assertEqual(rows, frame["cells"])
        # A diagnostic record cannot supply copper even with a session extension.
        seed = folder / "seed.ses"
        seed.write_bytes(capture.read_bytes())
        refused = subprocess.run([*args, "--initial-session", seed], capture_output=True)
        case.assertEqual(refused.returncode, 1)
        case.assertIn(b"expected '('", refused.stderr)
        case.assertEqual(session.read_bytes(), original)


def load_tests(loader, tests, pattern):
    # CTest starts in the build's tests directory. Standalone offline tests need no binary.
    exe = "hyperroute.exe" if os.name == "nt" else "hyperroute"
    build = Path.cwd().parent
    router = os.environ.get("KR_ROUTER")
    if not router and (build / "CMakeCache.txt").is_file():
        router = next((p for p in (build / exe, build / "Release" / exe, build / "Debug" / exe)
                       if p.is_file()), None)
    if router:
        tests.addTest(unittest.FunctionTestCase(lambda: check_cli(router), description="CLI conflict replay"))
    return tests


if __name__ == "__main__":
    unittest.main()
