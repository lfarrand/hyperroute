# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Validate Plan Item 131 bus lane-order sweep evidence against baselines and gates."""
from __future__ import annotations

import csv
import json
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SWEEP_DIR = ROOT / "bench" / "sweeps" / "2026-12-20_item131-bus-lane-order"
RESULTS_PATH = SWEEP_DIR / "results.json"
README_PATH = SWEEP_DIR / "README.md"
LEDGER_127 = ROOT / "bench" / "sweeps" / "2026-12-19_item127-pad-access" / "ledger.csv"


class BusLaneOrdersSweepTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.data = json.loads(RESULTS_PATH.read_text(encoding="utf-8"))

    def test_readme_exists_and_links_results(self) -> None:
        text = README_PATH.read_text(encoding="utf-8")
        self.assertIn("results.json", text)
        self.assertIn("--bus-lane-orders", text)
        self.assertIn("PC in use", text)

    def test_item127_ledger_threshold_matches_csv(self) -> None:
        counts: dict[str, dict[str, int]] = {}
        with LEDGER_127.open(encoding="utf-8", newline="") as f:
            for row in csv.DictReader(f):
                board = row["board"]
                if not board.startswith("fb_t2q"):
                    continue
                st = counts.setdefault(board, {"open": 0, "same_bus_blocker": 0})
                st["open"] += 1
                if (row.get("bus_blockers") or "").strip():
                    st["same_bus_blocker"] += 1
        ledger = self.data["item127_ledger"]
        self.assertEqual(ledger["boards"], counts)
        self.assertEqual(ledger["total_open"], 90)
        self.assertEqual(ledger["total_same_bus_blocker"], 69)
        self.assertGreaterEqual(ledger["total_same_bus_blocker"], 30)
        self.assertTrue(ledger["threshold_passed"])

    def test_all_29_boards_match_baselines_and_pass_kill_gate(self) -> None:
        demos_base = json.loads((ROOT / self.data["baselines"]["demos"]).read_text(encoding="utf-8"))
        krt_base = json.loads((ROOT / self.data["baselines"]["krt"]).read_text(encoding="utf-8"))
        expected = {
            ("demos", r["board"]): r for r in demos_base["routers"]["hyperroute"]
        }
        expected.update({
            ("krt", r["board"]): r for r in krt_base["routers"]["hyperroute"]
        })

        boards = self.data["boards"]
        self.assertEqual(len(boards), 29)
        seen = set()
        fbt2q_gain = 0
        for row in boards:
            key = (row["suite"], row["board"])
            self.assertNotIn(key, seen)
            seen.add(key)
            base = expected[key]
            self.assertEqual(row["baseline_routed"], base["routed"])
            self.assertEqual(row["baseline_connections"], base["connections"])
            self.assertEqual(row["baseline_new_drc"], 0)
            self.assertEqual(row["connections"], base["connections"])
            self.assertEqual(row["delta_routed"], row["routed"] - row["baseline_routed"])
            self.assertGreaterEqual(row["delta_routed"], 0, f"loss on {key}")
            self.assertEqual(row["new_drc"], 0, f"new DRC on {key}")
            blo = row["bus_lane_orders"]
            self.assertTrue(blo["enabled"])
            if row["board"].startswith("fb_t2q"):
                fbt2q_gain += row["delta_routed"]
                self.assertGreaterEqual(len(blo["attempts"]), 5)
                self.assertEqual(blo["attempts"][0]["label"], "default")
                self.assertEqual(blo["attempts"][0]["routed"], base["routed"])
        self.assertEqual(seen, set(expected.keys()))
        self.assertGreaterEqual(fbt2q_gain, 8)

        summary = self.data["summary"]
        self.assertEqual(summary["total_boards"], 29)
        self.assertEqual(summary["total_losses"], 0)
        self.assertEqual(summary["total_new_drc"], 0)
        self.assertEqual(summary["fbt2q_delta_routed"], fbt2q_gain)
        self.assertEqual(
            summary["demos_routed"],
            sum(r["routed"] for r in boards if r["suite"] == "demos"),
        )
        self.assertEqual(
            summary["krt_routed"],
            sum(r["routed"] for r in boards if r["suite"] == "krt"),
        )
        self.assertEqual(
            summary["demos_delta_routed"],
            sum(r["delta_routed"] for r in boards if r["suite"] == "demos"),
        )
        self.assertEqual(
            summary["krt_delta_routed"],
            sum(r["delta_routed"] for r in boards if r["suite"] == "krt"),
        )
        self.assertTrue(summary["kill_gate_passed"])


if __name__ == "__main__":
    unittest.main()
