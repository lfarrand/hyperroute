# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run next to collect.py. Use the recorded boards to exercise incomplete replays."""
from pathlib import Path
import unittest

import collect


class EvidenceTests(unittest.TestCase):
    def setUp(self):
        self.data = collect.load_json(Path(__file__).with_name("results.json"))
        self.rows = self.data["boards"]
        self.tiled = next(r for r in self.rows if r["board"] == "video-4x")

    def test_recorded_matrix(self):
        summary, failures = collect.check(self.rows)
        self.assertEqual(failures, [])
        self.assertEqual(summary, self.data["summary"])
        self.assertEqual(collect.tables(self.rows), Path(__file__).with_name("tables.md").read_text(encoding="utf-8"))

    def test_missing_suite_or_arm(self):
        self.assertTrue(collect.check([r for r in self.rows if r["suite"] != "krt"])[1])
        del self.tiled["arms"]["gr"]
        self.assertTrue(collect.check(self.rows)[1])

    def test_missing_thread_batch(self):
        self.tiled["determinism"]["both"].pop()
        self.assertIn("missing determinism", " ".join(collect.check(self.rows)[1]))

    def test_wrong_option_or_work_count(self):
        self.tiled["arms"]["rnd"]["rnd_endgame"]["rnd_decompose"] = False
        self.tiled["determinism"]["pe"][0]["searches"] += 1
        errors = " ".join(collect.check(self.rows)[1])
        self.assertIn("switch report", errors)
        self.assertIn("determinism counts", errors)


if __name__ == "__main__":
    unittest.main()
