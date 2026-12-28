#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline Item 483 checks. Set KR_MERGE_DEMO to a flat KiCad demo for live checks."""
from contextlib import redirect_stdout
import hashlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import semantic_design_merge as sm  # noqa: E402


def board(a=0, b=10, value="1k", layer="F.Cu"):
    def part(uid, pos, net, side):
        return (f'(footprint "R" (uuid "{uid}") (layer "{side}") (at {pos} 0) '
                f'(property "Value" "{value if uid == "A" else "2k"}" (at 0 2)) '
                f'(pad "1" smd rect (at 0 0) (size 2 2) (layers "{side}") '
                f'(net "{net}") (uuid "{uid}1")))')
    return ('(kicad_pcb (version 20240101) (layers (0 "F.Cu" signal) (31 "B.Cu" signal)) '
            + part("A", a, "VCC", "F.Cu") + part("B", b, "GND", layer) + ')')


def sch(pin="a", value="10", at=4):
    return (f'(kicad_sch (symbol (lib_id "Test:X") (uuid "s") (at {at} 2) '
            f'(property "Value" "{value}") (pin "1" (uuid "p") (net "{pin}"))))')


class SemanticMerge(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.paths = []
        self.before = {}

    def inputs(self, *texts, ext=sm.SCH, stem="test"):
        for folder, text in zip(("base", "left", "right"), texts):
            path = self.root / folder / (stem + ext)
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(text.encode())
            self.paths.append(path)
        self.output = self.root / ("candidate" + ext)
        self.before = {p: p.read_bytes() for p in self.paths}

    def tearDown(self):
        for path, data in self.before.items():
            self.assertEqual(data, path.read_bytes())

    def merge(self, **kwargs):
        return sm.merge(*self.paths, self.output, **kwargs)

    def test_independent_board_edits_and_repeatability(self):
        self.inputs(board(), board(a=2), board(value="4k7"), ext=sm.PCB)
        first = self.merge()
        self.assertFalse(first["accepted"])
        self.assertIn("refill", first["incomplete"])
        self.assertEqual([], first["conflicts"])
        expected = self.output.read_bytes()
        self.assertEqual(sm._parse(board(2, value="4k7")), sm._parse(expected.decode()))
        self.assertEqual(first["sha256"], hashlib.sha256(expected).hexdigest())
        self.output = self.root / "other.kicad_pcb"
        self.assertEqual(first, self.merge())
        self.assertEqual(expected, self.output.read_bytes())

    def test_symbol_move_and_escaped_value(self):
        self.inputs(sch(), sch(at=6), sch(value=r'A\"B'))
        self.assertTrue(self.merge()["written"])
        self.assertEqual(sm._parse(sch(at=6, value=r'A\"B')), sm._parse(self.output.read_text()))

    def test_each_pin_and_field_needs_its_own_decision(self):
        self.inputs(sch(), sch("b", "20"), sch("c", "30"))
        report = self.merge()
        self.assertFalse(self.output.exists())
        value, pin = report["conflicts"]
        self.assertIn(("pin", "1"), pin["path"])
        self.assertIn('(net "b")', pin["left"]["object"])
        self.assertEqual(['(net "c")'], pin["right"]["fields"])
        choices = {pin["id"]: "right"}
        partial = self.merge(decisions=choices)
        self.assertEqual(2, len(partial["conflicts"]))
        self.assertFalse(self.output.exists())
        choices[value["id"]] = {"value": '(property "Value" "47")'}
        report = self.merge(decisions=choices)
        self.assertEqual([choices[r["id"]] for r in report["conflicts"]],
                         [r["decision"] for r in report["conflicts"]])
        self.assertEqual(sm._parse(sch("c", "47")), sm._parse(self.output.read_text()))

    def test_same_pin_assigned_two_new_uuids(self):
        self.inputs(sch(), sch().replace('"p"', '"left"'), sch().replace('"p"', '"right"'))
        conflict, = self.merge()["conflicts"]
        self.assertEqual((("pin", "1"), ("uuid",)), conflict["path"][-2:])
        self.assertFalse(self.output.exists())
        self.merge(decisions={conflict["id"]: "left"})
        self.assertEqual(sm._parse(self.paths[1].read_text()), sm._parse(self.output.read_text()))

    def test_stale_duplicate_and_malformed_decisions(self):
        self.inputs(sch(), sch("b"), sch("c"))
        token = self.merge()["conflicts"][0]["id"]
        for decisions in ([], {"old": "left"}, {token: "both"}, {token: {"value": "(at 1 2)"}},
                          {token: {"value": "(net 1) (net 2)"}}, {token: {"value": "(net (at 1 2))"}}):
            with self.assertRaises(ValueError):
                self.merge(decisions=decisions)
        with self.assertRaises(ValueError):
            sm._unique([("id", "left"), ("id", "right")])
        self.paths[2].write_text(sch("d"))
        self.before[self.paths[2]] = self.paths[2].read_bytes()
        with self.assertRaisesRegex(ValueError, "stale"):
            self.merge(decisions={token: "left"})
        self.assertFalse(self.output.exists())

    def test_delete_value_does_not_hide_position_conflict(self):
        def moved(value, x):
            return sch(value=value).replace(f'"{value}")', f'"{value}" (at {x} 0))')

        self.inputs(moved("10", 0), moved("20", 1), moved("30", 2))
        value, position = self.merge()["conflicts"]
        choices = {value["id"]: {"value": None}}
        partial = self.merge(decisions=choices)
        self.assertEqual(position, partial["conflicts"][1])
        self.assertFalse(self.output.exists())
        choices[position["id"]] = "left"
        self.assertTrue(self.merge(decisions=choices)["written"])
        self.assertNotIn("property", self.output.read_text())

    def test_delete_changed_object(self):
        self.inputs(sch(), "(kicad_sch)", sch("new"))
        conflict, = self.merge()["conflicts"]
        self.assertEqual("delete/modify", conflict["reason"])
        self.assertEqual(("symbol", "s"), conflict["path"][-1])
        self.assertEqual([], conflict["left"]["fields"])
        self.assertFalse(self.output.exists())
        self.merge(decisions={conflict["id"]: "left"})
        self.assertEqual("(kicad_sch)", self.output.read_text().strip())

    def test_duplicate_unchanged_object_and_independent_change(self):
        dup = '(symbol (uuid "d"))'
        base = sch()[:-1] + dup + ")"
        self.inputs(base, base[:-1] + dup + ")", sch(at=7)[:-1] + dup + ")")
        conflict, = self.merge()["conflicts"]
        self.assertEqual("ambiguous identity", conflict["reason"])
        self.assertEqual(2, len(conflict["left"]["fields"]))
        with self.assertRaisesRegex(ValueError, "ambiguous"):
            self.merge(decisions={conflict["id"]: "left"})
        self.assertFalse(self.output.exists())
        self.merge(decisions={conflict["id"]: "right"})
        self.assertIn("(at 7 2)", self.output.read_text())

    def test_missing_identity_and_duplicate_nested_identity(self):
        self.inputs(sch(), sch().replace('(uuid "s")', ''), sch("b"))
        self.assertIn("ambiguous identity", [r["reason"] for r in self.merge()["conflicts"]])
        self.assertTrue(sm._ambiguous(sm._parse(sch().replace('(uuid "p")', '(uuid "s")'))))
        self.assertFalse(self.output.exists())

    def test_same_uuid_on_independent_additions(self):
        self.inputs(sch(), sch()[:-1] + '(wire (uuid "w")))',
                    sch()[:-1] + '(junction (uuid "W")))')
        conflicts = self.merge()["conflicts"]
        self.assertEqual(["ambiguous identity"] * 2, [c["reason"] for c in conflicts])
        self.assertFalse(self.output.exists())
        self.merge(decisions={c["id"]: "right" for c in conflicts})
        self.assertIn("(junction ", self.output.read_text())
        self.assertNotIn("(wire ", self.output.read_text())

    def test_library_pins_and_independent_additions(self):
        library = ('(kicad_sch (lib_symbols (symbol "x" (pin passive (number "1")) '
                   '(pin passive (number "2")))))')
        self.inputs(library, library[:-1] + '(wire (uuid "w")))',
                    library[:-1] + '(junction (uuid "j")))')
        self.assertFalse(self.merge()["conflicts"])
        self.assertIn('(wire (uuid "w"))', self.output.read_text())
        self.assertIn('(junction (uuid "j"))', self.output.read_text())

    def test_independent_moves_short_only_in_combination(self):
        self.inputs(board(), board(a=4), board(b=5), ext=sm.PCB)
        self.assertFalse(any(sm._shorts(path.read_text()) for path in self.paths))
        self.assertFalse(sm._shorts(board(4, 5, layer="B.Cu")))
        report = self.merge()
        self.assertFalse(report["accepted"])
        self.assertFalse(self.output.exists())
        self.assertEqual(["left", "right"], [f["against"] for f in report["new_faults"]])
        self.assertEqual("short: A1 / B1", report["new_faults"][0]["fault"])

    def test_sources_existing_output_and_wrong_type_refused(self):
        self.inputs(sch(), sch(), sch())
        self.output.write_text("keep")
        for path in (*self.paths, self.output, self.output.with_suffix(sm.PCB)):
            with self.assertRaises(ValueError):
                sm.merge(*self.paths, path)
        self.assertEqual("keep", self.output.read_text())
        with self.assertRaises(ValueError):
            sm.merge(*self.paths[:2], "other.kicad_pcb")

    def test_source_changed_while_checking(self):
        self.inputs(sch(), sch(), sch())

        def changed(report, paths, data, candidate, check):
            paths[1].write_bytes(b"external change")
            self.before[paths[1]] = b"external change"
            return candidate

        with mock.patch.object(sm, "_validate", changed), self.assertRaisesRegex(ValueError, "Source"):
            self.merge()
        self.assertFalse(self.output.exists())

    def project(self):
        self.inputs(board(), board(a=2), board(value="4k7"), ext=sm.PCB)
        for path in self.paths:
            path.with_suffix(sm.SCH).write_text(sch())
            path.with_suffix(".kicad_pro").write_text("{}")
        self.reports = []
        for _ in range(3):
            self.reports.extend([dict(kicad_version="10.0.9", violations=[], unconnected_items=[],
                                      schematic_parity=[]),
                                 dict(kicad_version="10.0.9", sheets=[dict(violations=[])])])

    def cli(self, *args):
        if args == ("version",):
            return "10.0.9"
        design = args[-1]
        self.assertNotIn(design.parent, [p.parent for p in self.paths])
        if args[0] == "pcb":
            for flag in ("--refill-zones", "--save-board", "--schematic-parity", "--all-track-errors"):
                self.assertIn(flag, args)
            design.write_bytes(design.read_bytes() + b"\n# refilled\n")
        args[-2].write_text(json.dumps(self.reports.pop(0)))

    def test_refill_checks_both_inputs_and_writes_only_checked_bytes(self):
        self.project()
        with mock.patch.object(sm, "_command", self.cli):
            result = self.merge(check=True)
        self.assertEqual([], self.reports)
        self.assertTrue(result["accepted"])
        self.assertTrue(result["refilled"])
        self.assertTrue(self.output.read_bytes().endswith(b"# refilled\n"))
        self.assertIn("4k7", self.output.read_text())
        self.assertEqual({"connectivity", "erc", "drc", "parity"}, set(result["checks"]["candidate"]))

    def test_new_fault_against_either_side_and_multiplicity(self):
        self.project()
        fault = dict(type="clearance", severity="error", items=[dict(uuid="A1"), dict(uuid="B1")])
        self.reports[0]["violations"] = [fault, fault]
        self.reports[2]["violations"] = [fault]
        self.reports[4].update(violations=[fault, fault], unconnected_items=[fault], schematic_parity=[fault])
        self.reports[5]["sheets"][0]["violations"] = [dict(type="pin", severity="warning", description="X")]
        with mock.patch.object(sm, "_command", self.cli):
            result = self.merge(check=True)
        self.assertFalse(result["accepted"])
        self.assertFalse(self.output.exists())
        self.assertEqual(7, len(result["new_faults"]))
        drc, = [f for f in result["new_faults"] if f["check"] == "drc"]
        self.assertEqual(("right", 1), (drc["against"], drc["count"]))

    def test_incomplete_reports_and_command_errors(self):
        self.project()
        for rows in (None, [{}], [1] * 499, [dict(type="short", severity="error", items=[{}])]):
            with self.assertRaises(ValueError):
                sm._findings(rows)
        with mock.patch.object(sm, "run_hidden", return_value=mock.Mock(returncode=1, stderr="failed")):
            self.assertIn("failed", self.merge(check=True)["incomplete"])
        with mock.patch.object(sm, "run_hidden", return_value=mock.Mock(returncode=0, stdout="9.0")):
            self.assertIn("10.0.9", self.merge(check=True)["incomplete"])
        del self.reports[4]["schematic_parity"]
        with mock.patch.object(sm, "_command", self.cli):
            result = self.merge(check=True)
        self.assertIn("schematic_parity", result["incomplete"])
        self.assertFalse(result["accepted"])
        self.assertFalse(self.output.exists())

    def test_zero_exit_with_failed_parity_or_truncation(self):
        self.project()
        refusal = "Failed to fetch schematic netlist for parity tests."
        with mock.patch.object(sm, "run_hidden", side_effect=[
                mock.Mock(returncode=0, stdout="10.0.9"), mock.Mock(returncode=0, stderr=refusal)]):
            self.assertIn(refusal, self.merge(check=True)["incomplete"])
        self.reports[5]["truncated"] = True
        with mock.patch.object(sm, "_command", self.cli):
            result = self.merge(check=True)
        self.assertIn("Incomplete", result["incomplete"])
        self.assertFalse(result["accepted"])
        self.assertFalse(self.output.exists())

    def test_missing_or_mismatched_companion(self):
        self.project()
        companion = self.paths[-1].with_suffix(sm.SCH)
        with mock.patch.object(sm, "_command", self.cli):
            companion.write_text(sch("other"))
            self.assertIn("Different project", self.merge(check=True)["incomplete"])
            companion.unlink()
            self.assertIn("incomplete", self.merge(check=True))
        self.assertFalse(self.output.exists())

    def test_command_line(self):
        self.inputs(sch(), sch("b"), sch("c"))
        stream = io.StringIO()
        with redirect_stdout(stream):
            self.assertEqual(1, sm.main(list(map(str, self.paths))))
        token = json.loads(stream.getvalue())["conflicts"][0]["id"]
        choices = self.root / "choices.json"
        choices.write_text(json.dumps({token: "left"}))
        with redirect_stdout(io.StringIO()):
            self.assertEqual(1, sm.main(list(map(str, [*self.paths, "--decisions", choices,
                                                       "--output", self.output]))))
        self.assertEqual(sm._parse(sch("b")), sm._parse(self.output.read_text()))

    def live_project(self, ext):
        demo = Path(os.environ["KR_MERGE_DEMO"]).with_suffix(ext)
        text = demo.read_text("utf-8-sig")
        if ext == sm.PCB:
            text = text.replace('(paper "A4")', '(paper "A4") (title_block (title "ECC Push-Pull") (rev "0.1"))')
        left = text.replace("ECC Push-Pull", "Item 483")
        right = text.replace('(rev "0.1")', '(rev "0.2")')
        self.assertNotEqual(text, left)
        self.assertNotEqual(text, right)
        self.inputs(text, left, right, ext=ext, stem=demo.stem)
        for path in self.paths:
            for other in (sm.PCB, sm.SCH, ".kicad_pro", ".kicad_dru"):
                if other != ext and demo.with_suffix(other).exists():
                    path.with_suffix(other).write_bytes(demo.with_suffix(other).read_bytes())
        result = self.merge(check=True)
        self.assertTrue(result["accepted"], result)
        self.assertIn("Item 483", self.output.read_text())
        self.assertIn('(rev "0.2")', self.output.read_text())

    @unittest.skipUnless(os.environ.get("KR_MERGE_DEMO"), "requires a KiCad 10.0.9 demo")
    def test_live_schematic(self):
        self.live_project(sm.SCH)

    @unittest.skipUnless(os.environ.get("KR_MERGE_DEMO"), "requires a KiCad 10.0.9 demo")
    def test_live_board(self):
        self.live_project(sm.PCB)


if __name__ == "__main__":
    unittest.main()
