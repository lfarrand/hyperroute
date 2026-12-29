# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 457. Check cable paths with synthetic boards and modules."""
import contextlib
import csv
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import cable_check as cable


def pair(a, b):
    return {"from": a, "to": b}


def wire(a, name, b):
    return dict(pair(a, b), wire=name)


def supply(rail="V"):
    return dict(role="supply", rail=rail)


GROUND = dict(role="ground")
PASSIVE = dict(role="passive")
BOARD = """(kicad_pcb (version 20241229) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
  (variants (variant (name "omit")))
  (net 1 "3V3") (net 2 "GND")
  (footprint "Test:Header" (layer "F.Cu") (at 10 10)
    (uuid "12345678-0123-4567-89ab-000000000001")
    (path "/12345678-0123-4567-89ab-000000000002")
    (property "Reference" "J1") (property "Value" "Header")
    (variant (name "omit") (dnp yes))
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "3V3"))
    (pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net 2 "GND"))
    (pad "3" smd rect (at 4 0) (size 1 1) (layers "F.Cu") (net 1 "3V3"))
    (pad "4" smd rect (at 6 0) (size 1 1) (layers "F.Cu"))
    (pad "5" smd rect (at 8 0) (size 1 1) (layers "F.Cu"))))"""


class Cables(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.router = os.environ.get("KR_ROUTER")
        self.data = dict(rails={"V": 3.3, "H": 5}, modules={}, wires={})

    def boards(self):
        if not self.router:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Set KR_ROUTER for the assembly check.")
            self.skipTest("Set KR_ROUTER for the assembly check.")
        (self.root / "unit.kicad_pcb").write_text(BOARD)
        (self.root / "unit.kicad_pro").write_text('{"schematic":{"variants":[{"name":"omit"}]}}')
        self.data["boards"] = {
            name: dict(pcb="unit.kicad_pcb", variant="", connectors={"J1": {"1": supply(), "2": GROUND}})
            for name in ("A", "B")}
        return self.data["boards"]

    def report(self):
        return cable.check(self.data, self.root, self.router)

    def cli(self, expected, raw=None):
        path = self.root / "cable.json"
        path.write_text(raw or json.dumps(self.data))
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = cable.main([str(path), "--router", self.router or "hyperroute"])
        self.assertEqual(code, expected, err.getvalue())
        return err.getvalue() if expected == 2 else json.loads(out.getvalue())

    def test_correct_cable_and_reversed_plug(self):
        self.boards()
        self.data["wires"] = {"red": pair("A.J1.1", "B.J1.1"), "black": pair("B.J1.2", "A.J1.2")}
        report = self.cli(0)
        self.assertEqual(report["status"], "pass")
        self.assertEqual(set(report["terminals"]), {"A.J1.1", "A.J1.2", "B.J1.1", "B.J1.2"})
        self.data["wires"] = {"red": pair("B.J1.2", "A.J1.1"), "black": pair("A.J1.2", "B.J1.1")}
        self.assertEqual(self.cli(1)["findings"], [
            dict(code="supply_conflict", path=[wire("A.J1.1", "red", "B.J1.2")]),
            dict(code="supply_conflict", path=[wire("A.J1.2", "black", "B.J1.1")])])
        self.assertEqual((self.root / "unit.kicad_pcb").read_text(), BOARD)
        self.assertFalse((self.root / "parts.json").exists())

    @unittest.skipUnless(os.environ.get("KR_HARNESS_CUT_LIST"), "Build the harness cut list tool.")
    def test_harness_cut_list_uses_checked_assembly_nets(self):
        self.boards()
        self.data["wires"] = {"red": pair("A.J1.1", "B.J1.1")}
        report = self.root / "checked.json"
        report.write_text(json.dumps(self.cli(0)))
        bundle = self.root / "bundle.json"
        ends = {name + ".J1.1": dict(node=name, net="3V3", part="T") for name in "AB"}
        segment = {"type": "Cu", "path": ["run"], "loop": 5, "loop_source": "D",
                   "from": dict(id="A.J1.1", strip=2, crimp=1, source="P"),
                   "to": dict(id="B.J1.1", strip=2, crimp=1, source="P")}
        data = dict(units="mm", branches={"run": dict(pair("A", "B"), length=50)},
                    ends=ends, wires={"red": [segment]})

        def run(fmt, code=0):
            result = subprocess.run([os.environ["KR_HARNESS_CUT_LIST"], report, bundle, fmt],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, code, result.stderr)
            if code:
                self.assertEqual(result.stdout, "")
                self.assertTrue(result.stderr)
            return result.stdout

        run("json", 2)  # No bundle file.
        bundle.write_text(json.dumps(data))
        run("other", 2)
        self.assertEqual(json.loads(run("json"))["stock"], {"Cu": 61})
        rows = list(csv.DictReader(io.StringIO(run("csv"))))
        self.assertEqual([(r["kind"], r["quantity"]) for r in rows],
                         [("cut", "61"), ("stock", "61"), ("terminals", "2")])
        ends["B.J1.1"]["net"] = "GND"
        bundle.write_text(json.dumps(data))
        run("csv", 2)

    def test_no_join_by_net_name_or_empty_net(self):
        boards = self.boards()
        boards["A"]["connectors"]["J1"].update({"4": supply(), "5": GROUND})
        boards["B"]["connectors"]["J1"] = {"1": GROUND, "2": supply()}
        self.data["forbidden"] = {"isolate": pair("A.J1.1", "B.J1.1")}
        self.assertEqual(self.report()["findings"], [])

    def test_short_through_third_board_and_forbidden_join(self):
        boards = self.boards()
        boards["C"] = dict(pcb="unit.kicad_pcb", variant="", connectors={"J1": {"1": PASSIVE, "3": PASSIVE}})
        self.data["wires"] = {"in": pair("A.J1.1", "C.J1.1"), "out": pair("C.J1.3", "B.J1.2")}
        self.data["forbidden"] = {"isolate": pair("B.J1.2", "A.J1.1")}
        path = [wire("A.J1.1", "in", "C.J1.1"), dict(pair("C.J1.1", "C.J1.3"), net="3V3"),
                wire("C.J1.3", "out", "B.J1.2")]
        self.assertEqual(self.report()["findings"], [dict(code="forbidden_join", rule="isolate", path=path),
                                                    dict(code="supply_conflict", path=path)])

    def test_variant_and_missing_pins(self):
        boards = self.boards()
        boards["B"]["variant"] = "omit"
        boards["A"]["connectors"].update({"J2": {"1": {}}, "J1": {"8": {}}})
        self.data["wires"] = {"red": pair("A.J1.8", "B.J1.1")}
        findings = self.cli(1)["findings"]
        self.assertEqual({f["terminal"]: f["reason"] for f in findings if "reason" in f},
                         {"A.J2.1": "missing_connector", "A.J1.8": "missing_pad",
                          "B.J1.1": "unfitted", "B.J1.2": "unfitted"})
        self.assertEqual([f["end"] for f in findings if "id" in f], ["from", "to"])

    def test_ambiguous_evidence_cannot_connect_pins(self):
        self.boards()
        board = self.root / "unit.kicad_pcb"
        board.write_text(BOARD.replace('pad "2"', 'pad "1"'))
        self.data["wires"] = {"red": pair("A.J1.1", "B.J1.1")}
        report = self.cli(1)
        self.assertEqual(report["terminals"]["A.J1.1"]["absent"], "ambiguous_pad")
        self.assertTrue(all(f["code"] == "absent_pin" for f in report["findings"]))
        board.write_text(BOARD.replace('(path "/12345678-0123-4567-89ab-000000000002")', ""))
        self.assertEqual(self.cli(1)["terminals"]["B.J1.1"]["absent"], "ambiguous_connector")

    def test_missing_connector_map_lists_each_wire_end(self):
        boards = self.boards()
        del boards["A"]["connectors"]
        self.data["wires"] = {"a": pair("A.J1.1", "B.J1.1"), "b": pair("A.J1.2", "B.J1.2")}
        self.assertEqual([f["terminal"] for f in self.cli(1)["findings"]], ["A.J1.1", "A.J1.2"])

    def test_short_through_module_and_shortest_path(self):
        self.data["modules"] = {"A": {"1": supply()}, "B": {"1": supply("H")}, "M": {"1": PASSIVE}}
        wires = self.data["wires"]
        wires.update({"b": pair("A.1", "M.1"), "c": pair("M.1", "B.1")})
        self.assertEqual(self.report()["findings"], [dict(code="supply_conflict", path=[
            wire("A.1", "b", "M.1"), wire("M.1", "c", "B.1")])])
        wires.update({"z": pair("A.1", "B.1"), "a": pair("B.1", "A.1")})
        report = self.report()
        self.assertEqual(report["findings"], [dict(code="supply_conflict", path=[wire("A.1", "a", "B.1")])])
        self.data["wires"] = dict(reversed(wires.items()))
        self.assertEqual(self.report(), report)

    def test_logic_and_voltage_limits_in_both_directions(self):
        self.data["modules"] = {"A": {"1": dict(role="input", low_v=0, high_v=3, min_v=0, max_v=4)},
                                "B": {"1": dict(role="output", low_v=0, high_v=3), "2": supply("H")}}
        self.data["wires"] = {"signal": pair("B.1", "A.1")}
        self.assertEqual(self.report()["findings"], [])
        for low, high in ((0.1, 3), (0, 2.9)):
            self.data["modules"]["B"]["1"].update(low_v=low, high_v=high)
            self.assertEqual(self.report()["findings"], [
                dict(code="logic_level", path=[wire("A.1", "signal", "B.1")])])
        self.data["wires"]["signal"]["from"] = "B.2"
        self.assertEqual(self.report()["findings"], [
            dict(code="voltage_limit", path=[wire("A.1", "signal", "B.2")])])

    def test_partial_logic_limits_across_module(self):
        self.data["modules"] = {"A": {"1": dict(role="output", high_v=5)},
                                "M": {"1": PASSIVE}, "Z": {"1": dict(role="input", max_v=3.3, low_v=0)}}
        self.data["wires"] = {"first": pair("A.1", "M.1"), "last": pair("M.1", "Z.1")}
        report = self.report()
        self.assertEqual(report["findings"], [dict(code="voltage_limit", path=[
            wire("A.1", "first", "M.1"), wire("M.1", "last", "Z.1")])])
        self.assertIn("low_v", report["terminals"]["A.1"]["not_checked"])
        self.assertIn("high_v", report["terminals"]["Z.1"]["not_checked"])

    def test_each_endpoint_and_unknown_limits(self):
        self.data.update(rails={"3V3": None}, modules={"M": {"GND": {}, "V": supply("3V3")}},
                         wires={"a": {}, "b": pair("X.1", "M.2")})
        report = self.cli(1)
        self.assertEqual([(f["id"], f["end"], f["terminal"]) for f in report["findings"]],
                         [("a", "from", None), ("a", "to", None), ("b", "from", "X.1"), ("b", "to", "M.2")])
        pins = report["terminals"]
        self.assertEqual(pins["M.GND"]["role"], "unknown")
        self.assertEqual(pins["M.GND"]["not_checked"], ["role", "min_v", "max_v", "low_v", "high_v"])
        self.assertEqual(pins["M.V"]["not_checked"], ["voltage"])

    def test_invalid_manifest(self):
        self.assertIn("Duplicate key", self.cli(2, '{"wires":{},"wires":{}}'))
        self.assertIn("no terminals", self.cli(2))
        for spec in ({"role": "bad"}, {"role": "ground", "rail": "V"}, supply("bad"),
                     {"min_v": False}, {"min_v": 5, "max_v": 0}, {"high_v": 1}, {"unknown": 1}):
            self.data["modules"] = {"M": {"1": spec}}
            self.assertIn("cable_check", self.cli(2))
        self.data["modules"] = {"M": {"1": {}}}
        self.data["wires"] = {"loop": pair("M.1", "M.1")}
        self.assertIn("different terminals", self.cli(2))
        self.data["boards"] = {"M": {}}
        self.assertIn("different identity", self.cli(2))
        self.data["boards"] = {"A": {}}
        self.assertIn("variant", self.cli(2))
        for raw in ('{"modules":{"":{}}}', '{"modules":[]}', '{"wires":{"":{}}}'):
            self.assertIn("cable_check", self.cli(2, raw))


if __name__ == "__main__":
    unittest.main()
