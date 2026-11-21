# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""bench/sweeps/2026-11-20_micro-ab/summ.py: the reference is the variant named `base`.

The script is a record of one sweep, but its table is quoted in docs/PERFORMANCE.md, and a
review found it took whichever variant came first in the CSV as the reference. These cases hold
the fix: rows in any order, a slice with no timed base, failed runs, an empty file.
"""
import io
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
SWEEP = os.path.join(ROOT, "bench", "sweeps", "2026-11-20_micro-ab")
SUMM = os.path.join(SWEEP, "summ.py")
HEADER = "round,slice,variant,wall_s,user_s,expansions,routed,session,rss_mb,thp_mb"


def run(rows):
    """Run summ.py on a CSV of `rows` (after the header); returns (exit code, stdout, stderr)."""
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "runs.csv")
        with io.open(path, "w", encoding="utf-8", newline="") as f:
            f.write("\n".join([HEADER] + rows) + "\n")
        p = subprocess.run([sys.executable, SUMM, path], capture_output=True, text=True)
        return p.returncode, p.stdout, p.stderr


def line(out, variant):
    for l in out.splitlines():
        if l.split()[:1] == [variant]:
            return l
    raise AssertionError(f"no line for {variant!r} in:\n{out}")


BASE = "0,board,base,201.0,200.0,1000,50,abcd,600,0"
THP = "0,board,thp,101.0,100.0,1000,50,abcd,610,512"


class MicroAbSummary(unittest.TestCase):
    def test_base_is_the_reference_whatever_the_order(self):
        for rows in ([BASE, THP], [THP, BASE]):
            code, out, _ = run(rows)
            self.assertEqual(code, 0, out)
            self.assertIn("1.000x", line(out, "base"))
            self.assertIn("2.000x", line(out, "thp"))
            self.assertIn("output identical", line(out, "thp"))

    def test_medians_and_ranges_are_per_variant(self):
        code, out, _ = run([THP, BASE, "1,board,base,221.0,220.0,1000,50,abcd,600,0",
                            "1,board,thp,111.0,110.0,1000,50,abcd,610,512"])
        self.assertEqual(code, 0, out)
        self.assertIn("n=2 median  210.00 s", line(out, "base"))
        self.assertIn("2.000x", line(out, "thp"))  # 210 / 105

    def test_a_slice_with_no_timed_base_is_an_error(self):
        code, out, _ = run([THP])
        self.assertEqual(code, 1)
        self.assertIn("no timed `base` run", out)
        self.assertNotIn("1.000x", out)
        # A base row that failed (no time) is not a base either.
        code, out, _ = run([THP, "0,board,base,3.0,,,exit 1,,,"])
        self.assertEqual(code, 1)
        self.assertIn("no timed `base` run (2 rows, 1 failed)", out)

    def test_a_failed_run_is_shown_and_fails_the_summary(self):
        code, out, _ = run([BASE, THP, "1,board,thp,3.0,,,exit 1,,,"])
        self.assertEqual(code, 1)
        self.assertIn("FAILED RUNS: 1", line(out, "thp"))
        self.assertIn("2.000x", line(out, "thp"))

    def test_a_variant_with_other_output_is_marked(self):
        code, out, _ = run([BASE, "0,board,thp,101.0,100.0,1001,50,abcd,610,512"])
        self.assertEqual(code, 0, out)
        self.assertIn("output DIFFERS", line(out, "thp"))

    def test_no_rows_is_an_error(self):
        code, out, err = run([])
        self.assertEqual(code, 1)
        self.assertIn("no rows to summarize", err)

    def test_the_committed_runs_still_give_the_documented_ratio(self):
        p = subprocess.run([sys.executable, SUMM, os.path.join(SWEEP, "full.csv")], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("1.144x", p.stdout)  # coldfire with huge pages, as docs/PERFORMANCE.md says


if __name__ == "__main__":
    unittest.main()
