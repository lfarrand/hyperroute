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

    def test_six_domains_class_and_scale(self):
        for domain in ev.DOMAINS:
            for group in "ABC":
                for scale, divisor in (("amplitude_db", 20), ("power_db", 10)):
                    with self.subTest(domain=domain, group=group, scale=scale):
                        row = dict(fixture(group), domain=domain, scale=scale, tolerance=0.1)
                        row["reference"]["sample"] = [-30, 0]
                        row["observed"]["sample"] = [-30 + divisor * math.log10(1.05), 0]
                        locks = {row["id"]: ev.registration(blind(row), blind=True)} if group == "B" else {}
                        score = ev.evaluate(row, locks)
                        self.assertEqual(score["domain"], domain)
                        self.assertTrue(score["passed"])
                        self.assertAlmostEqual(score["raw_error"], 0.05)
                        self.assertEqual(score["band"], 3)
                        del row["tolerance"]
                        with self.assertRaisesRegex(ValueError, "missing tolerance"):
                            ev.evaluate(row, locks)
        self.write(dict(fixture(), domain="invalid"))
        self.assertIn("invalid physics domain", self.cli(expected=2))

    def test_class_b_miss_history_survives_recovery(self):
        b = dict(fixture("B"), domain="EM")
        self.register(b)
        lock = ev.read(self.locks)[b["id"]]
        self.write(dict(b, domain="thermal"))
        self.assertIn("changed Class B", self.cli("--locks", self.locks, expected=2))
        b["observed"]["sample"] = [1, 0.25]
        self.write(b, fixture())
        self.cli("--locks", self.locks, "--expect-sha256", lock["ledger_sha256"], "--jsonl", self.base)
        first = ev.read(self.base)
        b["observed"]["sample"] = [1, 0]
        self.write(b, fixture())
        self.cli("--check-tier-slip", self.base, "--jsonl", self.after)
        recovered = ev.read(self.after)
        self.assertTrue(recovered[b["id"]]["passed"])
        self.assertNotEqual(recovered[b["id"]]["ledger_sha256"], first[b["id"]]["ledger_sha256"])
        miss, = recovered[b["id"]]["misses"]
        self.assertEqual(miss["raw_error"], 0.25)
        self.assertEqual(miss["inputs"], first[b["id"]]["inputs"])
        self.assertEqual(self.cli("--check-tier-slip", self.after), self.after.read_text(encoding="utf-8"))

        # Remove the miss from a passing row. Then rewrite all embedded hashes.
        expected = recovered[b["id"]]["ledger_sha256"]
        recovered[b["id"]]["misses"].clear()
        self.assertNotEqual(ev.ledger_sha256(recovered), expected)
        self.after.write_text("".join(ev.canonical(r) + "\n" for r in recovered.values()), encoding="utf-8")
        self.assertIn("ledger SHA-256", self.cli("--check-tier-slip", self.after, expected=2))
        for row in recovered.values():
            row["ledger_sha256"] = ev.ledger_sha256(recovered)
        self.after.write_text("".join(ev.canonical(r) + "\n" for r in recovered.values()), encoding="utf-8")
        self.assertIn("ledger SHA-256", self.cli("--check-tier-slip", self.after,
                                                "--expect-sha256", expected, expected=2))

        # Delete a failed row from both files. The surviving row must detect it.
        self.base.write_text(ev.canonical(first["case-A"]), encoding="utf-8")
        self.write(fixture())
        self.assertIn("ledger SHA-256", self.cli("--check-tier-slip", self.base, expected=2))

    def test_edited_tolerance_and_unregistered_result_cannot_authorize_a_run(self):
        b = fixture("B")
        self.register(b)
        self.write(b)
        lock = ev.read(self.locks)[b["id"]]
        lock["tolerance"] = math.nextafter(lock["tolerance"], 1)
        self.locks.write_text(ev.canonical(lock), encoding="utf-8")
        self.assertIn("ledger SHA-256", self.cli("--locks", self.locks, expected=2))
        self.assertFalse(ev.evaluate(b, {b["id"]: lock})["passed"])
        self.cli("--jsonl", self.base, expected=2)
        self.assertIn("changed lock", self.cli("--check-tier-slip", self.base, expected=2))

    def test_reject_hidden_observations_and_missing_seal(self):
        b = fixture("B")
        b["reference"]["probe"]["observed"] = 1
        self.write(blind(b))
        self.assertIn("unexpected reference", self.cli("--register", expected=2))
        del b["reference"]["probe"]["observed"]
        self.register(b)
        self.write(b)
        self.cli("--locks", self.locks, "--jsonl", self.base)
        score = ev.read(self.base)[b["id"]]
        del score["ledger_sha256"]
        self.base.write_text(ev.canonical(score), encoding="utf-8")
        self.assertIn("ledger SHA-256", self.cli("--check-tier-slip", self.base, expected=2))

    def test_singular_maximum_and_mismatched_window_block_convergence(self):
        row = fixture()
        row["refinement"] = dict(coarse=17, medium=5, fine=2, ratio=2)
        for support in ("nodal_max", "point"):
            for side in ("reference", "observed"):
                row[side]["probe"].update(metallic_corner=True, support=support)
            score = ev.evaluate(row, {})
            self.assertFalse(score["passed"])
            self.assertIsNone(score["convergence"])
            self.assertIn("singular_point", score["diagnostics"])
        for support in ("radius", "ring", "volume"):
            for side in ("reference", "observed"):
                row[side]["probe"].update(support=support, extent=1e-6)
            self.assertTrue(ev.evaluate(row, {})["passed"])
        row["observed"]["probe"]["high_hz"] = 1000.01
        row["observed"]["sample"] = [1, -0.02]
        row["resonance"] = dict(reference_hz=1000, observed_hz=1000.0009, linewidth_hz=0.1, spacing_hz=0.001)
        score = ev.evaluate(row, {})
        self.assertIsNone(score["convergence"])
        self.assertIn("probe_mismatch", score["diagnostics"])
        self.assertIn("unresolved_linewidth", score["diagnostics"])
        self.assertEqual(score["residual"], [0, -0.02])
        self.assertEqual(score["raw_error"], 0.02)

    def test_suite_replay_and_refined_volume(self):
        args = ["--suite", "--markdown", str(self.md), "--jsonl"]
        self.assertEqual(ev.main([*args, str(self.base)]), 0)
        report = self.md.read_bytes()
        scores = ev.read(self.base)
        self.assertEqual({s["domain"] for s in scores.values() if s["reference_class"] == "A"},
                         set(ev.DOMAINS))
        self.assertEqual({s["reference_class"] for s in scores.values()}, set("ABC"))
        self.assertEqual({name: row["band"] for name, row in scores.items()},
                         {"beam": 1, "diffusion": 1, "eveloy_so8_jesd51_3_1s0p": 4,
                          "eveloy_so8_jesd51_7_2s2p": 4, "le1": 1, "rlc": 3, "slab": 1,
                          "slab-parity": 1, "wave": 1, "wedge": 1, "wedge-peak": 1, "wire": 1})
        peak = scores["wedge-peak"]
        self.assertFalse(peak["passed"])
        self.assertIn("singular_point", peak["diagnostics"])
        self.assertIsNone(peak["convergence"])
        self.assertTrue(scores["slab-parity"]["passed"])
        self.assertTrue(scores["le1"]["passed"])
        self.assertLessEqual(scores["le1"]["raw_error"], 0.001)
        wedge = scores["wedge"]
        self.assertTrue(wedge["passed"])
        self.assertLessEqual(wedge["raw_error"], 0.02)
        self.assertGreater(wedge["convergence"]["order"], 1.5)
        self.assertLess(wedge["convergence"]["uncertainty"], 0.001)
        self.assertLess(scores["rlc"]["linewidth_fraction"], 0.01)
        self.assertGreater(scores["rlc"]["raw_error"], 0.017)
        self.assertIn(b"0.017997", report)
        self.assertEqual(sum(len(s.get("misses", [])) for s in scores.values()), 2)
        self.assertEqual(ev.main([*args, str(self.after), "--threads", "4",
                                  "--check-tier-slip", str(self.base)]), 0)
        self.assertEqual(report, self.md.read_bytes())
        self.assertEqual(self.base.read_bytes(), self.after.read_bytes())

    def test_gate_catches_each_adjacent_band_even_for_a_prior_miss(self):
        row = dict(fixture(), tolerance=0.0001)
        for before, after in ((0.001, 0.002), (0.01, 0.012), (0.1, 0.11)):
            row["observed"]["sample"] = [1, before]
            self.write(row)
            self.cli("--jsonl", self.base)
            row["observed"]["sample"] = [1, after]
            self.write(row)
            self.assertIn("tier slip", self.cli("--check-tier-slip", self.base, expected=2))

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
