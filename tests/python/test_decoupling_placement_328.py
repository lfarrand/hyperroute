# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for the measurement of plan item 328: decoupling capacitors at the supply pins."""
import contextlib
import io
import json
import os
from pathlib import Path
import statistics
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import decoupling_placement_eval as dpe  # noqa: E402
import placement_eval as pe  # noqa: E402

ROUTER = os.environ.get("KR_ROUTER", "")
SUPPLY_33 = ("C2", "C3", "C4", "C8")


class MeasurementTest(unittest.TestCase):
    def setUp(self):
        self.text = dpe.DEFAULT_BOARD.read_text(encoding="utf-8")

    def test_designer_distances(self):
        got = dpe.capacitor_distances(self.text)
        # C5 and C6 are signal capacitors.
        self.assertEqual(sorted(got), ["C1", "C2", "C3", "C4", "C7", "C8"])
        self.assertEqual({ref: round(v[2], 2) for ref, v in got.items()},
                         {"C1": 1.56, "C2": 2.10, "C3": 1.86, "C4": 4.12, "C7": 16.73, "C8": 5.44})
        self.assertEqual(got["C7"][:2], ("VBUS", "U2.2"))

    def test_withhold_moves_only_the_capacitors(self):
        withheld, refs = dpe.withhold_capacitors(self.text)
        self.assertEqual(sorted(refs), [f"C{i}" for i in range(1, 9)])
        before = pe.parse_kicad_pcb(self.text).footprints_by_ref
        after = pe.parse_kicad_pcb(withheld).footprints_by_ref
        self.assertEqual(sorted(before), sorted(after))
        for ref, part in before.items():
            moved = [p.board_x_mm for p in part.pads] != [p.board_x_mm for p in after[ref].pads]
            self.assertEqual(moved, ref in refs, ref)
        self.assertNotIn("(segment", withheld)

    def test_table_and_error(self):
        distances = {"C1": ("+3V3", "U1.1", 1.0), "C2": ("+3V3", "U1.2", 4.0)}
        table = dpe.format_table({"designer": distances, "runs": [
            {"weights": "inferred", "decoupling": "on", "seed": 2, "legal": False, "distances": distances}]})
        self.assertIn("| C2 | +3V3 | 4.00 | 4.00 |", table)
        self.assertIn("| Median | | 2.50 | 2.50 |", table)
        self.assertIn("| Largest | | 4.00 | 4.00 |", table)
        self.assertIn("| Legal | | | no |", table)
        with mock.patch.object(dpe.rt, "run_hidden", return_value=mock.Mock(stderr="bad board", returncode=1)):
            with self.assertRaisesRegex(RuntimeError, "bad board"):
                dpe.place("router", self.text, seed=1, weights="inferred", decoupling="none")

    @unittest.skipUnless(ROUTER, "KR_ROUTER is not set")
    def test_rule_places_each_capacitor_inside_its_limit(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "result.json")
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(dpe.main(["--router", ROUTER, "--json", out]), 0)
            result = json.loads(Path(out).read_text(encoding="utf-8"))
        runs = {(r["decoupling"], r["seed"]): r for r in result["runs"]}
        self.assertEqual(len(runs), 6)
        for seed in (1, 2, 3):
            off, on = runs["off", seed], runs["on", seed]
            self.assertTrue(off["legal"] and on["legal"])
            self.assertIsNone(off["report"])
            for func in (statistics.median, max):
                self.assertLess(func(v[2] for v in on["distances"].values()),
                                func(v[2] for v in off["distances"].values()))
            rows = {c["ref"]: c for c in on["report"]["capacitors"]}
            self.assertEqual(sorted(rows), ["C1", "C2", "C3", "C4", "C7", "C8"])
            for ref in SUPPLY_33:
                self.assertTrue(rows[ref]["met"], rows[ref])
                self.assertLessEqual(on["distances"][ref][2], rows[ref]["distance_mm"] + 0.001)
            for row in rows.values():
                self.assertEqual(row["met"], row["distance_mm"] <= row["limit_mm"])
                self.assertEqual(row["met"], not row["reason"])


if __name__ == "__main__":
    unittest.main()
