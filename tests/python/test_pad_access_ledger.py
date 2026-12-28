"""Check the pad access records for items 127 and 234 without KiCad."""
from collections import Counter
import contextlib
import csv
import io
import json
from pathlib import Path
import runpy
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

    def test_interference_only_on_matching_exits(self):
        changed = {r["board"] for r in rows("boards.csv") if r["same_as_263"] == "False"}
        ledger = {(r["board"], r["edge"]): r for r in rows("ledger.csv")
                  if r["board"] in changed or r["evidence"] == "bare only"}
        samples = rows("interference.csv")
        self.assertEqual(len(samples), 624)
        self.assertCountEqual([(r["board"], r["edge"]) for r in samples], list(ledger))
        for r in samples:
            original = ledger[r["board"], r["edge"]]
            self.assertEqual((r["net"], r["pad"]), (original["net"], original["pad"]))
            hits, first = json.loads(r["hits"]), json.loads(r["first_nets"])
            tested, blocked = int(r["tested"]), int(r["blocked"])
            self.assertNotIn(r["net"], hits)
            self.assertTrue(set(first) <= hits.keys())
            self.assertEqual(bool(first), bool(blocked))
            self.assertTrue(0 <= blocked <= min(tested, sum(hits.values())))
            self.assertTrue(all(0 < count <= blocked for count in hits.values()))
            self.assertEqual(tested == 0, original["evidence"] in ("rim", "static wall"))
            self.assertEqual(0 < tested == blocked, original["evidence"] == "bare only")
            if original["evidence"] == "bare only":
                self.assertEqual(r["first_layer"], original["layer"])
                for key in ("x0_um", "y0_um", "x1_um", "y1_um"):
                    self.assertEqual(r[key], original[key])

    def test_partial_interference_and_opposite_pads(self):
        survey = rows("interference.csv")
        u3 = [r for r in survey if r["board"] == "haasoscope_pro_max_test" and r["pad"].startswith("U3-")]
        self.assertEqual(len(u3), 80)
        self.assertTrue(all(int(r["tested"]) > int(r["blocked"]) for r in u3))
        self.assertEqual(sum("GND" in json.loads(r["hits"]) for r in u3), 35)
        for board, pad, other, tested, hits, peer_hits in [
                ("haasoscope_pro_max_test", "U3-C3", "IC1-A9", 64, {"GND": 15}, {}),
                ("orangecrab_ext_pll", "U3-B15", "U4-F3", 21, {"ECP5_VREF": 21}, {}),
                ("ulx3s", "AE1-1", "U1-G1", 45, {}, {"CLK_25MHz": 15})]:
            row, = [r for r in survey if r["board"] == board and r["pad"] == pad]
            peer, = [r for r in rows("opposite.csv") if r["board"] == board]
            self.assertEqual((peer["edge"], peer["net"], peer["pad"]), (row["edge"], row["net"], other))
            self.assertEqual((int(row["tested"]), json.loads(row["hits"])), (tested, hits))
            self.assertEqual((int(peer["tested"]), json.loads(peer["hits"])), (64, peer_hits))

    def test_glasgow_explanations_are_separate_from_local_hits(self):
        local = {(r["net"], r["pad"]): json.loads(r["hits"]) for r in rows("interference.csv")
                 if r["board"] == "glasgow_revC"}
        diagnostics = rows("glasgow.csv")
        self.assertCountEqual([(r["net"], r["pad"]) for r in diagnostics], list(local))
        dynamic = [r for r in diagnostics if r["kind"] == "blocked by other nets"]
        self.assertEqual(len(dynamic), 17)
        self.assertTrue(all(int(r["forward"]) > 0 and int(r["reverse"]) > 0 for r in dynamic))
        overlap = [r for r in dynamic if any(b["net"] in local[r["net"], r["pad"]]
                                             for b in json.loads(r["blockers"]))]
        self.assertEqual(len(overlap), 9)
        self.assertEqual(sum(bool(local[r["net"], r["pad"]]) for r in diagnostics if r["kind"] == "static"), 30)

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


class LargeBoardAccess(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = SWEEPS / "2026-12-25_item234-large-board-pad-access"
        cls.audit = runpy.run_path(str(cls.folder / "audit.py"))

    def test_ledger_and_decision(self):
        path = self.folder / "results.json"
        with contextlib.redirect_stdout(io.StringIO()):
            self.audit["main"](["--check", str(path)])
        runs = json.loads(path.read_text(encoding="utf-8"))["runs"]
        for label, run in runs.items():
            with self.subTest(label=label):
                self.assertEqual(len(run["boards"]), 6)
                self.assertEqual(sum(b["connections"] for b in run["boards"]), 14444)
                self.assertEqual(sum(b["kicad_open"] for b in run["boards"]), run["summary"]["totals"]["open"])
                with (self.folder / f"{label}.csv").open(encoding="utf-8", newline="") as stream:
                    pads = list(csv.DictReader(stream))
                grid = [p for p in pads if p["access"] == "grid-only"]
                self.assertEqual(run["summary"]["reopen_128"], len(grid) >= 20 or bool(run["summary"]["conflicts"]))
                for b in run["boards"]:
                    self.assertRegex(b["ses_sha256"], r"^[0-9a-f]{64}$")
                    self.assertRegex(b["dsn_sha256"], r"^[0-9a-f]{64}$")
                    self.assertEqual(b["new_violations"], 0)
        for strict, original in zip(runs["strict"]["boards"], runs["original"]["boards"]):
            if strict["rule_arguments"] == original["rule_arguments"]:
                self.assertEqual(strict, original)

    def test_decision_uses_distinct_pads_on_the_six_boards(self):
        for label, expected in (("strict", (6098, 1, 1184, 13)), ("original", (5574, 0, 1180, 1))):
            with self.subTest(label=label):
                with (self.folder / f"{label}.csv").open(encoding="utf-8", newline="") as stream:
                    pads = list(csv.DictReader(stream))
                by_access = Counter(r["access"] for r in pads)
                self.assertEqual((sum(bool(r["edge"]) for r in pads), by_access["grid-only"],
                                  by_access["walled"], by_access["neck-down"]), expected)
                self.assertEqual(Counter(r["access"] for r in pads if not r["edge"]), {"walled": 300})
                grid = [(r["board"], r["pad"], r["layer"], r["stub_um"]) for r in pads if r["access"] == "grid-only"]
                self.assertEqual(grid, [("jetson-agx-thor-baseboard", "U8-19", "F.Cu", "100")]
                                 if label == "strict" else [])
                self.assertFalse(self.audit["summary"](pads)["reopen_128"])

    def test_track_without_a_pad_counts_as_one_connection(self):
        with (self.folder / "strict.csv").open(encoding="utf-8", newline="") as stream:
            track, = [r for r in csv.DictReader(stream) if r["access"] == "non-pad"]
        self.assertEqual((track["board"], track["net"], track["pad"]),
                         ("jetson-agx-thor-baseboard", "VCC_IN", ""))
        self.assertEqual(self.audit["counts"]([track]), dict(pads=0, open=1, no_terminal=0, non_pad=1,
                                                              **dict.fromkeys(self.audit["CLASSES"], 0)))
        self.assertFalse(self.audit["summary"]([track])["reopen_128"])

    def test_group_order_does_not_change_the_selected_pad(self):
        select = self.audit["select_pads"]
        why = {("A", p): "no terminal" for p in ("J-2", "J-3")}
        groups = [["J-1"], ["J-2", "J-3"], ["J-4", "J-5"]]
        expected = [("A", "J-2", "J-4", True), ("A", "J-3", "J-4", False),
                    ("A", "J-1", "J-4", True)]
        self.assertEqual(select({"A": groups, "B": [["U-1"]]}, why), expected)
        self.assertEqual(select({"A": [g[::-1] for g in groups[::-1]]}, why), expected)
        self.assertEqual(len(select({"N": [[str(i)] for i in range(702)]}, {})), 701)

    def test_gate_and_class_clearance(self):
        summary = self.audit["summary"]
        pad = dict(board="board", ref="U", net="A", layer="F.Cu", access="grid-only",
                   kind="SMD", reason="no terminal", edge="1", clearance_um="10", stub_um="10",
                   x0_um="0", y0_um="0", x1_um="100", y1_um="0")
        pads = [dict(pad, pad=f"U-{i}") for i in range(20)]
        self.assertFalse(summary(pads[:19])["reopen_128"])
        self.assertTrue(summary(pads)["reopen_128"])
        other = dict(pads[1], net="B", y0_um="35", y1_um="35", clearance_um="25")
        self.assertFalse(summary([pads[0], other])["reopen_128"])
        other["clearance_um"] = "26"
        self.assertEqual(summary([pads[0], other])["conflicts"], [["board", "U-0", "U-1"]])
        for change in (dict(layer="B.Cu"), dict(ref="V"), dict(board="second"), dict(net="A")):
            self.assertFalse(summary([pads[0], dict(other, **change)])["reopen_128"])
        distance = self.audit["_seg_dist"]
        self.assertEqual(distance(0, 0, 2, 2, 0, 2, 2, 0), 0)
        self.assertEqual(distance(0, 0, 0, 0, 3, 4, 3, 5), 5)

    def test_incorrect_ledger(self):
        validate = self.audit["validate_board"]
        board = json.loads((self.folder / "results.json").read_text(encoding="utf-8"))["runs"]["strict"]["boards"][0]
        record = self.audit["records"]("strict")[board["board"]]
        with (self.folder / "strict.csv").open(encoding="utf-8", newline="") as stream:
            pads = [r for r in csv.DictReader(stream) if r["board"] == board["board"]]
        for change in (dict(new_violations=1), dict(routed=0), dict(by_net={}), dict(counts={})):
            with self.assertRaises(ValueError):
                validate(dict(board, **change), pads, record)
        with self.assertRaisesRegex(ValueError, "duplicate pad"):
            validate(board, pads + [dict(pads[0], edge="")], record)
        with self.assertRaisesRegex(ValueError, "incorrect evidence"):
            validate(board, [dict(pads[0], access="invalid"), *pads[1:]], record)

    def test_terminal_evidence(self):
        parse = self.audit["reasons"]
        detail = dict(net="A", reasons=["time limit reached: U-1 U-2", "no legal grid terminal: obstructed by B: U-3"])
        report = dict(unrouted_details=[detail], notes=["pad U-2 (net A) has no legal grid terminal"])
        self.assertEqual(parse(report), {("A", "U-1"): "time limit reached",
                                         ("A", "U-2"): "no terminal", ("A", "U-3"): "no terminal"})
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            parse(dict(unrouted_details=[detail, detail]))


if __name__ == "__main__":
    unittest.main()
