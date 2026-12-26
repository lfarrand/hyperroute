# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the interface report with synthetic KiCad 10 projects."""
import csv
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import interface_diff as diff
import kicad_noswig as noswig


def project(folder, changed=False, mismatch=False):
    folder.mkdir()
    board = folder / "unit.kicad_pcb"
    board.with_suffix(".kicad_pro").write_text(json.dumps({"schematic": {"variants": ["A", "B"]}}))
    parts = [
        ("J1", "Header", ["INT2" if changed else "INT", "GND"]),
        ("U1", "CPU", ["SCL", "SDA"] if changed else ["SDA", "SCL"]),
        ("U2", "Sensor", ["BOOT", "VCC"]),
        ("R1", "10k" if changed else "4k7", ["SDA", "VCC"]),
        ("R2", "0R", ["BOOT", "GND"]),
    ]
    lib, symbols, footprints = [], [], []
    uid = "12345678-0123-4567-89ab-00000000000"
    nets = sorted({n for _, _, signals in parts for n in signals})
    for i, (ref, value, signals) in enumerate(parts, 1):
        fields = f'(property "Reference" "{ref}") (property "Value" "{value}")'
        variant = '(variant (name "B") (dnp yes))' if ref in ("U2", "R2") else ""
        pins, pads = [], []
        for number, net in enumerate(signals, 1):
            pins.append(f'(pin passive line (at 0 {number * 5} 0) (length 2.54) '
                        f'(name "IO{number}" (effects (font (size 1 1)))) '
                        f'(number "{number}" (effects (font (size 1 1)))))')
            symbols.append(f'(label "{net}" (at {i * 20} {30 - number * 5} 0) (effects (font (size 1 1))))')
            if mismatch and ref == "U1" and number == 1:
                net = "GND"
            pads.append(f'(pad "{number}" smd rect (at 0 {number * 5}) (size 1 1) '
                        f'(layers "F.Cu") (net {nets.index(net)+1} "/{net}"))')
        lib.append(f'''(symbol "Test:{ref}" (in_bom yes) (on_board yes)
            (property "Reference" "{ref[0]}") (property "Value" "{value}")
            (symbol "{ref}_1_1" {" ".join(pins)}))''')
        symbols.append(f'''(symbol (lib_id "Test:{ref}") (at {i*20} 30 0) (unit 1)
            (in_bom yes) (on_board yes) (dnp no) (uuid "{uid}{i}")
            {fields} (property "Footprint" "Test:FP")
            (instances (project "unit" (path "/{uid}0" (reference "{ref}") (unit 1) {variant}))))''')
        footprints.append(f'''(footprint "Test:FP" (layer "F.Cu") (uuid "{uid}{i}")
            (at {i*20} 30) {fields} (path "/{uid}{i}") (attr smd) {variant} {" ".join(pads)})''')
    board.with_suffix(".kicad_sch").write_text(f'''(kicad_sch (version 20250114)
        (generator "eeschema") (uuid "{uid}0") (lib_symbols {" ".join(lib)})
        {" ".join(symbols)} (sheet_instances (path "/" (page "1"))))''')
    table = " ".join(f'(net {i} "/{net}")' for i, net in enumerate(nets, 1))
    board.write_text(f'''(kicad_pcb (version 20241229) (generator "pcbnew")
        (title_block (rev "C"))
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (5 "F.SilkS" user) (25 "Edge.Cuts" user))
        (variants (variant (name "A")) (variant (name "B")))
        {table} (gr_text "REV C" (at 5 5) (layer "F.SilkS") (effects (font (size 1 1))))
        {" ".join(footprints)})''')
    return board


class Interface(unittest.TestCase):
    def setUp(self):
        if not (os.environ.get("KR_ROUTER") and shutil.which("kicad-cli")):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Set KR_ROUTER and install KiCad 10.0.9.")
            self.skipTest("The live check needs KR_ROUTER and KiCad.")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.board = project(self.root / "before")

    def reports(self, *args):
        def files(folder):
            return {p.relative_to(folder): p.read_bytes() for p in folder.rglob("*") if p.is_file()}

        original = files(self.root)
        results = []
        for name in ("first", "second"):
            out = self.root / name
            diff.main([str(self.board), *map(str, args), "--out", str(out)])
            results.append(files(out))
        self.assertEqual(results[0], results[1])
        for path in self.root.iterdir():
            if path.name not in ("first", "second"):
                self.assertEqual(files(path), {p.relative_to(path.name): data for p, data in original.items()
                                              if p.parts[0] == path.name})
        data, md, csv_text = (results[0][Path(n)].decode() for n in ("interface.json", "interface.md", "findings.csv"))
        self.assertNotIn(str(self.root), data)
        self.assertIn(diff.LIMIT, md)
        report = json.loads(data)
        rows = {(r["reference"], r["pin"]): r for r in report["rows"]}
        self.assertEqual(len(rows), len(report["rows"]))
        issues = list(csv.DictReader(io.StringIO(csv_text)))
        self.assertEqual([(r["reference"], r["pin"], r["status"]) for r in issues],
                         [(*key, r["status"]) for key, r in rows.items() if r["status"] != "unchanged"])
        for r in issues:
            self.assertEqual((r["finding"], r["reviewer"], r["decision"]), ("", "", ""))
            self.assertIn(r["baseline"], md)
            self.assertIn(r["candidate"], md)
        return report, rows

    def test_revision_connector_i2c_and_pull_up(self):
        other = project(self.root / "after", changed=True)
        report, rows = self.reports(other)
        self.assertEqual(report["counts"], dict(changed=4, unchanged=2, not_checked=0))
        for side in ("baseline", "candidate"):
            self.assertTrue(report[side]["schematic_parity"]["passed"])
            self.assertEqual(report[side]["title_revision"], "C")
            self.assertEqual(report[side]["silkscreen"], ["REV C"])
        for ext in ("kicad_pcb", "kicad_sch"):
            self.assertNotEqual(report["baseline"]["sha256"]["unit." + ext],
                                report["candidate"]["sha256"]["unit." + ext])
        for ref, number, before, after in [("J1", "1", "/INT", "/INT2"),
                                           ("U1", "1", "/SDA", "/SCL"), ("U1", "2", "/SCL", "/SDA")]:
            row = rows[ref, number]
            self.assertEqual(row["status"], "changed")
            for side, net in [("baseline", before), ("candidate", after)]:
                pin = row[side]
                self.assertEqual((pin["reference"], pin["pin"], pin["name"], pin["type"], pin["population"],
                                  pin["schematic_net"], pin["pcb_net"]),
                                 (ref, number, "IO" + number, "passive", "fitted", net, net))
        for number, side, value in [("1", "baseline", "4k7"), ("2", "candidate", "10k")]:
            self.assertEqual(rows["U1", number][side]["passives"],
                             [dict(reference="R1", value=value, population="fitted", nets=["/SDA", "/VCC"])])

    def test_variants_sensor_and_boot_strap(self):
        report, rows = self.reports("--variants", "A", "B")
        self.assertEqual(report["baseline"]["sha256"], report["candidate"]["sha256"])
        self.assertEqual(report["counts"], dict(changed=3, unchanged=3, not_checked=0))
        for side, state in [("baseline", "fitted"), ("candidate", "dnp")]:
            self.assertEqual(rows["U2", "1"][side]["population"], state)
            self.assertEqual(rows["U2", "1"][side]["passives"],
                             [dict(reference="R2", value="0R", population=state, nets=["/BOOT", "/GND"])])
            self.assertEqual(rows["J1", "2"][side]["population"], "fitted")
        self.assertEqual(rows["J1", "2"]["status"], "changed")

    def test_control(self):
        report, _ = self.reports(self.board)
        self.assertEqual(report["counts"], dict(changed=0, unchanged=6, not_checked=0))

    def test_missing_data(self):
        other = project(self.root / "after")
        other.with_suffix(".kicad_sch").unlink()
        report = diff.compare(self.board, other, router=os.environ["KR_ROUTER"])
        self.assertEqual(report["counts"]["not_checked"], 6)
        self.assertFalse(report["candidate"]["schematic_parity"]["checked"])
        report = diff.compare(self.board, variants=("A", "absent"), router=os.environ["KR_ROUTER"])
        self.assertEqual(report["counts"]["not_checked"], 6)
        self.assertTrue(report["candidate"]["issues"])
        self.assertEqual(report["rows"][0]["candidate"]["population"], "unknown")

    def test_parity(self):
        other = project(self.root / "after", mismatch=True)
        report, rows = self.reports(other)
        parity = report["candidate"]["schematic_parity"]
        expected = noswig.run_schematic_parity(str(other), require_schematic=True)
        self.assertTrue(parity["checked"])
        self.assertFalse(parity["passed"])
        self.assertEqual(parity["parity_types"], expected["parity_types"])
        self.assertGreater(parity["net_conflict_count"], 0)
        self.assertEqual(report["counts"]["not_checked"], 6)
        pin = rows["U1", "1"]["candidate"]
        self.assertEqual((pin["schematic_net"], pin["pcb_net"]), ("/SDA", "/GND"))

    def test_review_record_checks_the_routed_board(self):
        import test_review_record as review

        run = review.Run()
        run.setUp()
        self.addCleanup(run.doCleanups)
        for mismatch in (False, True):
            board = project(self.root / str(mismatch), mismatch=mismatch)
            sheets = review.kr.keep_schematic(str(board), run.dir, "demo")
            shutil.copyfile(board, run.path("demo.routed.kicad_pcb"))
            run.finish()
            manifest = run.load("demo.run.json")
            manifest["files"].update({Path(p).relative_to(run.dir).as_posix(): review.kr.file_sha256(p)
                                      for p in sheets if Path(p).is_file()})
            run.put("demo.run.json", manifest)
            record = run.record()
            self.assertEqual(review.schema_errors(record, review.SCHEMA), [])
            self.assertEqual(record["schematic_parity"]["status"], "failed" if mismatch else "passed")
            self.assertNotIn(review.rr.SCHEMATIC_LIMIT, record["not_shown"])
            self.assertIn("Schematic parity", review.rr.record_html(record))
        with mock.patch.object(noswig, "run_schematic_parity", side_effect=RuntimeError("No report")):
            failed = run.record()
        self.assertIn(review.rr.SCHEMATIC_LIMIT, failed["not_shown"])
        self.assertEqual(failed["schematic_parity"]["detail"], "No report")


class Incomplete(unittest.TestCase):
    def test_incomplete_kicad_outputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            board = project(Path(tmp) / "base")
            report = board.parent / "parity.json"
            report.write_text("{}")
            with mock.patch.object(noswig, "run_schematic_parity", return_value={"checked": True}):
                self.assertFalse(diff._parity(board)["checked"])
            with mock.patch.object(diff.kr, "run_hidden") as run:
                run.return_value.returncode = 0
                path = board.parent / "pins.xml"
                node = '<node ref="U1" pin="1"/>'
                for nets, error in [("", "no pins"), ("<net><node/></net>", "no reference"),
                                    (f'<net name="A">{node}</net><net name="B">{node}</net>', "More than one")]:
                    path.write_text(f"<export><nets>{nets}</nets></export>")
                    with self.assertRaisesRegex(ValueError, error):
                        diff._netlist(board, "")
                (board.parent / "parts.json").write_text("{}")
                with self.assertRaisesRegex(ValueError, "does not identify"):
                    diff._assembly(board, "B", "router")
            with self.assertRaisesRegex(ValueError, "nonempty"):
                diff.compare(board, variants=["A", " "])

    def test_partial_population_and_missing_cells(self):
        with tempfile.TemporaryDirectory() as tmp:
            board = project(Path(tmp) / "base")
            pins = {("J1", "2"): dict(name="GND", type="passive", schematic_net="/GND")}
            part = dict(reference="J1", uuid="12345678-0123-4567-89ab-000000000001",
                        path="/12345678-0123-4567-89ab-000000000001", value="Header", dnp=False)
            with mock.patch.object(diff, "_parity", return_value={"passed": True, "checked": True}), \
                    mock.patch.object(diff, "_netlist", return_value=pins), \
                    mock.patch.object(diff, "_assembly", return_value=[part]):
                report = diff.compare(board, board)
            self.assertEqual(report["counts"]["not_checked"], 6)
            self.assertEqual(report["rows"][1]["baseline"]["passives"][0]["population"], "unknown")
            with self.assertRaises(ValueError):
                diff.compare(board)

    def test_missing_netlist_and_sheet(self):
        with tempfile.TemporaryDirectory() as tmp:
            board = project(Path(tmp) / "base")
            with mock.patch.object(diff, "_parity", return_value={"passed": True, "checked": True}), \
                    mock.patch.object(diff, "_netlist", side_effect=ValueError("No netlist")), \
                    mock.patch.object(diff, "_assembly", return_value=[]):
                report = diff.compare(board, board)
            self.assertEqual(report["counts"]["not_checked"], 6)
            self.assertEqual(report["baseline"]["issues"], ["No netlist"])
            board.with_suffix(".kicad_sch").write_text(
                '(kicad_sch (version 20250114) (sheet (property "Sheetfile" "missing.kicad_sch")))')
            self.assertFalse(diff._parity(board)["checked"])


if __name__ == "__main__":
    unittest.main()
