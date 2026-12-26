# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the bus lane orders for items 131 and 293."""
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


class LargeBusSweepTest(unittest.TestCase):
    record = ROOT / "bench/sweeps/2026-12-26_item293-lane-order"
    orders = {"default", "middle-out", "reversed", "outside-in", "pad-row-position"}

    def rows(self, filename):
        with (self.record / filename).open(encoding="utf-8", newline="") as stream:
            return list(csv.DictReader(stream))

    def test_each_order_covers_the_same_buses_and_counts_each_search_once(self):
        sources = json.loads((ROOT / "bench/corpus/large/large-sources.json").read_text(encoding="utf-8"))
        boards = {Path(path).stem for path in sources}
        groups = {}
        for row in self.rows("buses.csv"):
            key = (row["board"], row["threads"], row["order"], row["limit"])
            buses = groups.setdefault(key, {})
            self.assertNotIn(row["cluster"], buses)
            buses[row["cluster"]] = row

        layouts, attempts = {}, {}
        for run in self.rows("orders.csv"):
            board = run["board"]
            key = (board, run["threads"], run["order"], run["limit"])
            buses = groups.pop(key)
            layout = {i: (bus["width"], bus["connections"]) for i, bus in buses.items()}
            self.assertEqual(layout, layouts.setdefault(board, layout), key)
            attempts.setdefault(board, set()).add(run["order"])
            self.assertEqual(int(run["violations"]), 0, key)
            for field in ("connections", "routed"):
                self.assertEqual(sum(int(bus[field]) for bus in buses.values()), int(run[field]), key)
            self.assertEqual(sum(int(bus["negotiation"]) for bus in buses.values()), int(run["pass_work"]), key)
            fine = sum(int(bus["fine"]) for bus in buses.values())
            if board == "polarfire-som" and run["order"] in {"outside-in", "reversed"} and run["stopped"] == "0":
                self.assertLess(fine, int(run["expansions"]) - int(run["coarse"]), key)
            else:
                self.assertEqual(fine, int(run["expansions"]) - int(run["coarse"]), key)
            if int(run["stopped"]):
                self.assertLess(int(run["previous"]), int(run["limit"]), key)
                self.assertLessEqual(int(run["limit"]), int(run["pass_work"]), key)
        self.assertFalse(groups)
        self.assertEqual(attempts, {board: self.orders for board in boards})
        self.assertEqual(sum(map(len, layouts.values())), 344)

    def test_limit_keeps_the_six_extra_connections(self):
        runs = self.rows("orders.csv")
        gains = {}
        for base in (r for r in runs if r["order"] == "default"):
            board = base["board"]
            width = sum(int(b["width"]) for b in self.rows("buses.csv")
                        if b["board"] == board and b["order"] == "default")
            old = max(2_000_000, int(base["expansions"]))
            limit = min(old, max(int(base["pass_work"]), 100_000 * width * int(base["layers"])))
            attempts = [base]
            low = 10_000 * width * int(base["layers"])
            if base["connections"] != base["routed"]:
                for order in sorted(self.orders - {"default"}):
                    trials = {int(r["limit"]): r for r in runs if r["board"] == board and r["order"] == order}
                    self.assertLessEqual(int(trials[low]["routed"]), int(base["routed"]), board)
                    previous = trials[old]
                    self.assertLess(int(previous["pass_work"]), limit)
                    self.assertEqual(int(previous["stopped"]), 0)
                    if limit in trials:
                        self.assertEqual(trials[limit]["sha256"], previous["sha256"])
                    attempts.append(previous)
            best = min(attempts, key=lambda a: (-int(a["routed"]), int(a["vias"]), float(a["track_mm"])))
            self.assertEqual(best["new_drc"], "0", board)
            if best != base:
                gains[board] = (best["order"], int(best["routed"]) - int(base["routed"]))
        self.assertEqual(gains, {
            "polarfire-som": ("middle-out", 4),
            "jetson-agx-thor-baseboard": ("pad-row-position", 1),
            "k410t-devboard": ("outside-in", 1),
        })

    def test_polarfire_orders_and_session_match_at_one_and_sixteen_threads(self):
        rows = self.rows("polarfire.csv")
        self.assertEqual(len(rows), 10)
        by_thread = {}
        for row in rows:
            threads = row.pop("threads")
            by_thread.setdefault(threads, {})[row["order"]] = row
        self.assertEqual(set(by_thread["1"]), self.orders)
        self.assertEqual(by_thread["1"], by_thread["16"])
        attempts = {r["order"]: r for r in self.rows("orders.csv")
                    if r["board"] == "polarfire-som" and r["limit"] in {"0", "710020715"}}
        for order, row in by_thread["1"].items():
            self.assertEqual(row["limit"], "506800000")
            self.assertEqual(row["winner"], "middle-out")
            self.assertEqual(row["session_sha256"], attempts["middle-out"]["sha256"])
            for field in ("connections", "routed", "vias", "violations", "expansions", "stopped"):
                self.assertEqual(row[field], attempts[order][field], (order, field))

    def test_default_routes_match_the_29_board_records(self):
        expected = {}
        for series in ("pc/0037", "krt-boards/0031"):
            path, = (ROOT / "bench/history").glob(series + "_*.json")
            data = json.loads(path.read_text(encoding="utf-8"))
            expected.update({r["board"]: r for r in data["routers"]["hyperroute"]})
        rows = self.rows("gate.csv")
        self.assertEqual(len(rows), 29)
        self.assertEqual({r["board"] for r in rows}, set(expected))
        for row in rows:
            board = row["board"]
            base = expected[board]
            self.assertEqual(int(row["baseline"]), base["routed"], board)
            for field in ("routed", "connections", "expansions"):
                self.assertEqual(int(row[field]), base[field], (board, field))
            self.assertEqual(int(row["new_drc"]), 0, board)
        affected = [r["board"] for r in rows if int(r["layers"]) >= 8 and int(r["width"]) >= 162]
        self.assertEqual(affected, ["haasoscope_pro_max_test"])

    def test_limit_stops_the_reversed_order_after_pass_19_on_haasoscope(self):
        board = "haasoscope_pro_max_test"
        gate = next(r for r in self.rows("gate.csv") if r["board"] == board)
        data = json.loads((self.record / (board + ".json")).read_text(encoding="utf-8"))
        new, old = data["runs"]
        self.assertEqual((new["limit"], old["limit"]), ("new", "old"))
        self.assertEqual(old["report"]["budget_per_order"], int(gate["expansions"]))
        limit = new["report"]["budget_per_order"]
        self.assertEqual(limit, sum(data["default_pass_work"]))
        passes = new["selected_pass_work"]
        self.assertEqual(len(passes), 19)
        self.assertEqual(passes, old["selected_pass_work"][:-1])
        self.assertLess(sum(passes[:-1]), limit)
        self.assertGreaterEqual(sum(passes), limit)
        for run, count, stopped in ((old, 345, False), (new, 351, True)):
            self.assertEqual(run["board"], board)
            self.assertEqual(run["new_drc"], 0)
            self.assertEqual(run["routed"], count)
            report = run["report"]
            self.assertEqual({a["label"] for a in report["attempts"]}, self.orders)
            self.assertEqual(report["attempts"][0]["routed"], int(gate["routed"]))
            winner = report["attempts"][report["winner_index"]]
            self.assertEqual(winner["label"], "reversed")
            self.assertEqual(winner["routed"], count)
            self.assertEqual(winner["budget_stopped"], stopped)


if __name__ == "__main__":
    unittest.main()
