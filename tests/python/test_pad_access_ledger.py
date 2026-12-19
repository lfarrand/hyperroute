"""Check the filed item 127 evidence without KiCad or a routing run."""
from collections import Counter
import csv
import json
from pathlib import Path
import unittest

SWEEPS = Path(__file__).resolve().parents[2] / "bench/sweeps"
AUDIT = SWEEPS / "2026-12-19_item127-pad-access"


def rows(name):
    with (AUDIT / name).open(encoding="utf-8", newline="") as f:
        return list(csv.DictReader(f))


class PadAccessLedger(unittest.TestCase):
    def test_one_pad_per_open_edge_and_net(self):
        records = json.loads((SWEEPS / "2026-12-19_item94-escape-lanes/results.json").read_text(encoding="utf-8"))
        summary = rows("boards.csv")
        self.assertEqual(len(summary), 29)
        self.assertEqual({r["board"] for r in summary}, {r["board"] for r in records})
        ledger = rows("ledger.csv")
        self.assertEqual(len(ledger), 778)
        self.assertEqual(len({(r["board"], r["net"], r["pad"]) for r in ledger}), len(ledger))
        for result in records:
            board = result["board"]
            edges = [r for r in ledger if r["board"] == board]
            self.assertEqual([int(r["edge"]) for r in edges], list(range(1, 1 + result["connections"] - result["routed"])))
            if result["off_board"]:
                self.assertEqual((board, len(edges), result["off_board"]), ("multichannel_mixer-unrouted", 0, 40))
            else:
                self.assertEqual(Counter(r["net"] for r in edges), result["open_by_net"])

    def test_grid_terminals_walls_and_witnesses(self):
        ledger = rows("ledger.csv")
        grid, = [r for r in ledger if r["access"] == "grid-only"]
        self.assertEqual((grid["board"], grid["pad"], grid["reason"], grid["width_um"]),
                         ("rp2350_fpga_eensy_prePlane", "RN1-2", "no terminal", "200"))
        self.assertEqual(Counter(r["access"] for r in ledger if r["reason"] == "no terminal"),
                         {"grid-only": 1, "walled": 35})
        self.assertEqual(sum(bool(r["bus_blockers"]) for r in ledger), 69)
        self.assertEqual(Counter(r["evidence"] for r in ledger),
                         {"full-width": 677, "static wall": 58, "bare only": 13, "rim": 30})
        for r in ledger:
            self.assertEqual(r["access"] == "walled", r["evidence"] == "static wall")
            self.assertEqual(bool(r["layer"]), r["access"] != "walled")
            if r["layer"]:
                self.assertEqual(r["stub_um"], r["width_um"])
            if r["evidence"] in ("bare only", "rim"):
                self.assertEqual(r["access"], "other")
            if r["board"] == "ulx3s" and r["pad"] == "AE1-1":
                self.assertEqual(r["cause"], "indeterminate")

    def test_totals_by_board_and_kind(self):
        ledger = rows("ledger.csv")
        for name, key in [("boards.csv", "board"), ("kinds.csv", "kind")]:
            groups = rows(name)
            self.assertEqual(sum(int(g["open"]) for g in groups), len(ledger))
            for group in groups:
                subset = [r for r in ledger if r[key] == group[key]]
                self.assertEqual(len(subset), int(group["open"]))
                for category in ("grid-only", "walled", "neck-down", "other"):
                    self.assertEqual(sum(r["access"] == category for r in subset), int(group[category]))
                self.assertEqual(sum(bool(r["bus_blockers"]) for r in subset), int(group["same_bus"]))
                self.assertEqual(sum(r["evidence"] == "bare only" for r in subset), int(group["bare_only"]))
