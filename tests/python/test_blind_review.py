# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline checks for the frozen item 274 review packet."""
from collections import Counter
import csv
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SWEEP = ROOT / "bench/sweeps/2026-12-26_item274-blind-review"
sys.path.insert(0, str(SWEEP))
import sample


class BlindReview(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.proofs, cls.ledger, cls.pads = sample.sources()
        cls.cases, cls.excluded = sample.eligible(cls.proofs, cls.ledger, cls.pads)
        cls.keys = sample.select(cls.proofs, cls.cases)

    def test_population_and_coverage(self):
        counts = Counter(map(sample.edge, self.proofs))
        self.assertEqual(Counter(counts.values()), {1: 227, 2: 17})
        lookup = Counter((p["board"], p["net"], p["pad"]) for p in self.proofs)
        self.assertEqual(len(lookup), len(self.proofs))
        self.assertEqual(self.excluded, {"multiple proofs": 34, "track or via": 14, "duplicate pad number": 6})
        self.assertEqual(len(self.cases), 207)
        self.assertEqual(len(self.keys), 50)
        self.assertEqual(len(set(self.keys)), 50)
        self.assertTrue(all(counts[key] == 1 for key in self.keys))
        selected = [self.cases[key][0] for key in self.keys]
        self.assertEqual({p["board"] for p in selected}, {p["board"] for p in self.proofs})
        self.assertEqual({p["item227_cause"] for p in selected}, {"boxed-in", "fine-pitch"})
        self.assertEqual({tuple(p["obstacle_classes"]) for p in selected},
                         {("same_part_pad",), ("other_part_pad",), ("other_part_pad", "same_part_pad")})
        self.assertEqual(len({(p["board"], p["net"], p["pad"]) for p in selected}), 50)
        endpoints = {(r["board"], r["net"], tuple(sorted(r["ends"].split(" <-> "))))
                     for r in self.ledger if sample.edge(r) in self.keys}
        self.assertEqual(len(endpoints), 50)

    def test_seed_and_packet_are_reproducible(self):
        self.assertEqual(sample.SEED, "274")
        cases, _ = sample.eligible(self.proofs[::-1], self.ledger[::-1], self.pads)
        self.assertEqual(sample.select(self.proofs[::-1], cases), self.keys)
        self.assertNotEqual(set(sample.select(self.proofs, cases, "275")), set(self.keys))
        files = sample.packet(self.keys, cases)
        self.assertEqual(set(files), {"README.md", "cases.md", "answers.csv"})
        self.assertEqual(files, {p.name: p.read_bytes() for p in (SWEEP / "review").iterdir()})
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "review"
            sample.write_packet(out, files)
            with self.assertRaises(FileExistsError):
                sample.write_packet(out, {"answers.csv": b""})
            self.assertEqual((out / "answers.csv").read_bytes(), files["answers.csv"])

    def test_only_neutral_evidence_and_blank_answers(self):
        files = sample.packet(self.keys, self.cases)
        ids = [f"R{i:02}" for i in range(1, 51)]
        answers = list(csv.reader(files["answers.csv"].decode().splitlines()))
        self.assertEqual(answers, [["case", "classes", "evidence"]] + [[i, "", ""] for i in ids])
        rows = [line.strip("| ").split(" | ") for line in files["cases.md"].decode().splitlines()
                if line.startswith("| R")]
        self.assertEqual([r[0] for r in rows], ids)
        for row, key in zip(rows, self.keys):
            proof, locations = self.cases[key]
            self.assertEqual(row[1:], [key[0], proof["net"], *locations])
            self.assertEqual(row[3].split()[0], proof["pad"])
        # Changing every private field must leave the public bytes unchanged.
        masked = {k: ({field: v if field in ("board", "net", "pad") else "PRIVATE" for field, v in p.items()},
                      loc) for k, (p, loc) in self.cases.items()}
        self.assertEqual(sample.packet(self.keys, masked), files)
        for word in (*sample.gap_report.BARE_BOARD_OBSTACLE_CLASSES, "boxed-in", "fine-pitch", "obstacle_ids"):
            self.assertNotIn(word, files["cases.md"].decode())
        instructions = files["README.md"].decode()
        self.assertNotRegex(instructions, r"R\d\d|item22[79]|obstacle_ids|boxed-in|fine-pitch")
        for code in sample.gap_report.BARE_BOARD_OBSTACLE_CLASSES:
            self.assertEqual(instructions.count(f"| `{code}` |"), 1)

    def test_invalid_inputs_stop_selection(self):
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            sample.checked(sample.PROOFS, "0" * 64)
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            sample.eligible(self.proofs, self.ledger + self.ledger[:1], self.pads)
        with self.assertRaisesRegex(ValueError, "Unmatched"):
            sample.eligible(self.proofs, [], self.pads)
        key = self.keys[0]
        proof = self.cases[key][0]
        row = next(r for r in self.ledger if sample.edge(r) == key)
        focus = next(end for end in row["ends"].split(" <-> ")
                     if proof["pad"] in sample.gap_report._ledger_end_pads(end))
        with self.assertRaisesRegex(ValueError, "Invalid endpoints"):
            sample.eligible([proof], [dict(row, ends=f"{focus} <-> {focus}")], self.pads)
        pads = self.pads.copy()
        pads[key[0], proof["pad"]] = []
        with self.assertRaisesRegex(ValueError, "Check pad"):
            sample.eligible(self.proofs, self.ledger, pads)
        with self.assertRaisesRegex(ValueError, "Invalid obstacle"):
            sample.select([dict(proof, obstacle_classes=[])], self.cases)
        with self.assertRaisesRegex(ValueError, "no eligible"):
            sample.select(self.proofs, {k: v for k, v in self.cases.items() if len(v[0]["obstacle_classes"]) == 1})
        with self.assertRaisesRegex(ValueError, "50 distinct"):
            sample.select([proof], {key: self.cases[key]})


if __name__ == "__main__":
    unittest.main()
