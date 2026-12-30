# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise the offline scorecard with synthetic inputs, never measured claims."""
import contextlib
import copy
import io
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS))
import multiphysics_eval as ev


def fixture(group="A"):
    probe = dict(reference=group, support="point", extent=0, metallic_corner=False,
                 location="centre", excitation="unit", low_hz=990, high_hz=1010)
    field = dict(probe=probe, sample=[1, 0], sample_hz=1000)
    return dict(id="case-" + group, source="synthetic test", scale="linear",
                tolerance=0.01, reference=field, observed=copy.deepcopy(field),
                provenance=dict(engine_sha="a" * 64, mesh_sha="b" * 64, assumptions=[], missing=[]))


def blind(row):
    return {k: v for k, v in row.items() if k not in ("observed", "provenance")}


class Harness(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.cases = self.root / "cases.jsonl"
        self.locks = self.root / "locks.jsonl"
        self.base = self.root / "before.jsonl"
        self.after = self.root / "after.jsonl"
        self.md = self.root / "report.md"

    def write(self, *rows):
        self.cases.write_text("".join(json.dumps(r) + "\n" for r in rows), encoding="utf-8")

    def cli(self, *args, expected=0):
        with contextlib.redirect_stderr(io.StringIO()) as err, contextlib.redirect_stdout(io.StringIO()) as out:
            code = ev.main([str(self.cases), *map(str, args)])
        self.assertEqual(code, expected, err.getvalue())
        return err.getvalue() if expected else out.getvalue()

    def register(self, b):
        self.write(blind(b))
        self.cli("--register", "--jsonl", self.locks)

    def test_blind_miss_survives_and_threads_match(self):
        b = fixture("B")
        self.register(b)
        self.cli("--register", "--jsonl", self.locks, expected=2)
        b["observed"]["sample"] = [2, 0]
        self.write(fixture("C"), b, fixture())
        self.cli("--locks", self.locks, "--jsonl", self.base, "--markdown", self.md)
        report = self.md.read_bytes()
        self.assertIn(b"outside_tolerance", report)
        self.assertNotIn(b"\r", report)
        self.write(fixture(), b, fixture("C"))
        self.cli("--threads", 4, "--check-tier-slip", self.base, "--jsonl", self.after,
                 "--markdown", self.md)
        self.assertEqual(self.base.read_bytes(), self.after.read_bytes())
        self.assertEqual(report, self.md.read_bytes())
        scores = ev.read(self.after)
        self.assertEqual(list(scores), ["case-A", "case-B", "case-C"])
        self.assertFalse(scores["case-B"]["passed"])
        self.assertEqual(scores["case-B"]["band"], 4)
        self.assertEqual(scores["case-B"]["inputs"], b)
        self.write(fixture(), fixture("C"))
        self.assertIn("deleted", self.cli("--check-tier-slip", self.base, expected=2))

    def test_lock_covers_tolerance_reference_and_source(self):
        b = fixture("B")
        self.assertEqual(ev.tolerance_lock("fixture", "a" * 64, 0.01),
                         "5f8adf3037dbd4d800f0289b4c1726139d857f926662ab1deb82ab0fa5641ac1")
        self.register(b)
        self.write(b)
        self.cli("--register", expected=2)
        self.cli(expected=2)
        self.cli("--locks", self.locks, "--jsonl", self.base)
        for key, value in (("tolerance", math.nextafter(0.01, 1)), ("source", "different")):
            self.write(dict(b, **{key: value}))
            self.assertIn("changed Class B", self.cli("--check-tier-slip", self.base, expected=2))
        self.write(dict(b, tolerance_sha="0" * 64))
        self.assertIn("changed lock", self.cli("--check-tier-slip", self.base, expected=2))
        self.write(b)
        altered = ev.read(self.locks)["case-B"]
        altered["tolerance_sha"] = "0" * 64
        self.locks.write_text(json.dumps(altered), encoding="utf-8")
        self.cli("--check-tier-slip", self.base, "--locks", self.locks, expected=2)
        b["reference"]["probe"]["reference"] = "A"
        self.write(b)
        self.cli("--check-tier-slip", self.base, expected=2)

    def test_tier_slip_process_exit(self):
        a = fixture()
        a["tolerance"] = 0.5
        self.write(a)
        self.cli("--jsonl", self.base)
        self.write(dict(a, source="another reference"))
        self.assertIn("changed comparison", self.cli("--check-tier-slip", self.base, expected=2))
        for shift in (0.002, 0.012, 0.2):
            a["observed"]["sample"] = [1, shift]
            self.write(a)
            self.assertIn("tier slip", self.cli("--check-tier-slip", self.base, expected=2))
        proc = subprocess.run([sys.executable, str(TOOLS / "multiphysics_eval.py"),
                               str(self.cases), "--check-tier-slip", str(self.base)],
                              text=True, capture_output=True, check=False)
        self.assertEqual(proc.returncode, 2)
        self.assertIn("tier slip", proc.stderr)
        self.assertEqual(json.loads(proc.stdout)["band"], 4)

    def test_resonance_never_aligns_the_sample(self):
        a = fixture()
        a["resonance"] = dict(reference_hz=1000, observed_hz=1000.0009, linewidth_hz=0.1, spacing_hz=0.001)
        current = 1 / complex(1, (1000 - 1000.0009**2 / 1000) / 0.1)
        a["observed"]["sample"] = [current.real, current.imag]
        self.write(a)
        score = json.loads(self.cli())
        self.assertAlmostEqual(score["linewidth_fraction"], 0.009)
        self.assertGreater(score["raw_error"], 0.017)
        self.assertFalse(score["passed"])
        a["resonance"]["observed_hz"] = 1001
        a["resonance"]["spacing_hz"] = 1
        score = ev.evaluate(a, {})
        self.assertIn("unresolved_linewidth", score["diagnostics"])
        self.assertIn("resonance_shift", score["diagnostics"])
        a["resonance"]["linewidth_hz"] = 0
        self.assertIsNone(ev.evaluate(a, {})["linewidth_fraction"])

    def test_corner_support_and_refinement(self):
        a = fixture()
        for field in ("reference", "observed"):
            a[field]["probe"]["metallic_corner"] = True
        self.assertEqual(ev.evaluate(a, {})["diagnostics"], ["singular_point"])
        a["reference"]["probe"].update(support="volume", extent=1)
        self.assertIn("probe_mismatch", ev.evaluate(a, {})["diagnostics"])
        a["observed"] = copy.deepcopy(a["reference"])
        a["refinement"] = dict(coarse=1.16, medium=1.04, fine=1.01, ratio=2)
        score = ev.evaluate(a, {})
        self.assertTrue(score["passed"])
        self.assertAlmostEqual(score["convergence"]["order"], 2)
        self.assertAlmostEqual(score["convergence"]["uncertainty"], 0.01)
        a["refinement"]["ratio"] = 1
        a["provenance"]["missing"].append("load")
        self.assertEqual(ev.evaluate(a, {})["diagnostics"], ["missing_inputs", "unresolved_refinement"])

    def test_db_and_shape_checks(self):
        a = fixture("C")
        a["reference"]["sample"] = [0, 0]
        a["observed"]["sample"] = [-20, 0]
        for scale, error in (("amplitude_db", 0.9), ("power_db", 0.99)):
            a["scale"] = scale
            self.assertAlmostEqual(ev.evaluate(a, {})["raw_error"], error)
        for key in ("tolerance", "provenance", "reference", "source"):
            self.write({k: v for k, v in a.items() if k != key})
            self.cli(expected=2)
        for invalid in (True, 0, -1, float("nan")):
            self.write(dict(a, tolerance=invalid))
            self.cli(expected=2)
        self.write(a, a)
        self.cli(expected=2)
        self.write(a)
        self.cli("--jsonl", self.cases, expected=2)
        self.cases.write_text('{"id":"a","id":"b"}', encoding="utf-8")
        self.cli(expected=2)


if __name__ == "__main__":
    unittest.main()
