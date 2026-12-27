# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Single-side routing and fitted jumper tests (item 503)."""

import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import single_side as ss
import kicad_noswig as ns


def board(side, pieces):
    return f"""(kicad_pcb (version 20260206) (generator "pcbnew")
      (general (thickness 1.6)) (paper "A4")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal)
        (36 "B.SilkS" user) (37 "F.SilkS" user) (38 "B.Mask" user) (39 "F.Mask" user)
        (44 "Edge.Cuts" user) (46 "B.CrtYd" user) (47 "F.CrtYd" user)
        (48 "B.Fab" user) (49 "F.Fab" user))
      (setup (pad_to_mask_clearance 0))
      (gr_rect (start 0 0) (end 20 20) (stroke (width 0.1) (type solid))
        (fill no) (layer "Edge.Cuts") (uuid "{ns._deterministic_uuid('edge')}"))
      {pieces})"""


def footprint(side, ref, x, y, pads, path=""):
    face = side[0]
    return f"""(footprint "Pads" (layer "{side}") (uuid "{ns._deterministic_uuid(ref)}")
        (at {x} {y})
        (property "Reference" "{ref}" (at 0 0) (layer "{face}.Fab") (hide yes))
        (property "Value" "10k" (at 0 0) (layer "{face}.Fab") (hide yes))
        (property "Description" "Resistor" (at 0 0) (layer "{face}.Fab") (hide yes))
        (path "/{path}") (sheetname "/") (sheetfile "test.kicad_sch") (attr smd)
        {''.join(f'(pad "{i}" smd rect (at {px} {py}) (size 1 1) (layers "{side}" "{face}.Mask") '
                 f'(net "{net}") (pintype "passive") (uuid "{ns._deterministic_uuid(ref+str(i))}"))'
                 for i, (px, py, net) in enumerate(pads, 1))})"""


class ConnectionTests(unittest.TestCase):
    def test_only_standalone_gerber_comments_can_be_ignored(self):
        layers = ["F.Cu", "B.Cu"]
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for side, other in (("F.Cu", "B.Cu"), ("B.Cu", "F.Cu")):
                for line in ("G04 control*", "G45*", "D03*", "G04 control*G45*",
                             "G04 control*%ADD10C,0.200000*%D10*X4000000Y-4000000D03*",
                             "G04 bad comment", "G04 control**", "G04 control* "):
                    def export(*args):
                        output = Path(args[args.index("--output") + 1])
                        plot = output / f"test-{other.replace('.', '_')}.gbr"
                        plot.write_text(f"%FSLAX46Y46*%\n%MOMM*%\n%LPD*%\nG01*\n{line}\nM02*\n", encoding="utf-8")

                    with self.subTest(side=side, line=line), patch.object(ss, "run", export):
                        if line == "G04 control*":
                            self.assertEqual(ss.check_plots(root / "test.kicad_pcb", layers, side, root), [other])
                        else:
                            with self.assertRaisesRegex(ValueError, "empty plot"):
                                ss.check_plots(root / "test.kicad_pcb", layers, side, root)

    def test_artwork_and_layer_sets(self):
        for side, other in (("F.Cu", "B.Cu"), ("B.Cu", "F.Cu")):
            fp = footprint(side, "R2", 2, 2, [(0, 0, "/A"), (2, 0, "/A")])
            sheet = ns.parse_sexpr('(kicad_sch (label "A" (at 101.6 46.99 0)))')[0]
            annotation = '(dimension (layer "F.Fab") (gr_text "size" (layer "B.Fab")))'
            clean = board(side, fp + annotation + '(target plus (layer "F.SilkS"))')
            ss.validate(ns.parse_board(clean), sheet, recipe(side))
            stackup = f'(stackup (layer "{side}" (type "copper")) (layer "{other}" (type "copper")))'
            ss.check_side(ns.parse_board(clean.replace("(setup ", "(setup " + stackup)), side)
            for bad in (
                f'(target plus (layer "{other}"))',
                f'(dimension (type center) (layer "{other}"))',
                f'(property "Drawing" "value" (layer "{other}"))',
                f'(gr_text "A" (layer "{side}"))',
                f'(table (layer "F.Fab") (cells (table_cell "A" (layer "{other}"))))',
                f'(image (layers "F.Fab" "{other}"))',
                f'(gr_line (layer "F.Fab") (layers "{other}"))',
                '(gr_text "A" (layers "*.Cu"))', '(gr_line (layers "F&B.Cu"))',
                '(target plus (layer "unspecified"))', '(dimension (layer 2))',
                '(gr_rect (layers (layer "B.Cu")))', '(target plus)',
                '(future_copper_object (layer "B.Cu"))', '(unknown_artwork)',
                '(group (layer_set 0x5))', '(group (layer_mask 0x5))',
            ):
                with self.subTest(side=side, bad=bad), self.assertRaises(ValueError):
                    ss.validate(ns.parse_board(board(side, fp + bad)), sheet, recipe(side))
            for bad in (
                fp.replace(f'(layer "{side[0]}.Fab") (hide yes)', f'(layer "{other}")', 1),
                fp[:-1] + f'(fp_text user "A" (layer "{other}")))',
                fp[:-1] + f'(dimension (layer "{other}")))',
                fp[:-1] + '(unsupported_feature))',
                fp.replace(f'(layers "{side}"', f'(layers "{side}" "In7.Cu"'),
                fp.replace(f'(layers "{side}"', f'(layers "{side}" "unknown"'),
                fp.replace(f'(layer "{side}")', '(layer "unknown")', 1),
            ):
                with self.subTest(side=side, bad=bad), self.assertRaises(ValueError):
                    ss.check_side(ns.parse_board(board(side, bad)), side)

    def test_only_fitted_part_bridges_real_copper(self):
        for side, other in (("F.Cu", "B.Cu"), ("B.Cu", "F.Cu")):
            def fixture(net):
                return footprint(side, "R1", 2, 10, [(0, 0, "/A"), (16, 0, net)])

            original = ns.parse_board(board(side, fixture("/A")))
            link = dict(reference="JP1", value="10k", footprint="Pads", length_um=4000,
                        moved_pin=["R1", "2"], terminals=[dict(net="/A", pin="1", at_nm=[8000000, 10000000]),
                                                        dict(net="/B", pin="2", at_nm=[12000000, 10000000])])
            pieces = fixture("/B") + footprint(side, "JP1", 8, 10, [(0, 0, "/A"), (4, 0, "/B")])
            wire = f'(segment (start 2 10) (end 8 10) (width 0.2) (layer "{side}") (net "/A"))'
            wire2 = f'(segment (start 12 10) (end 18 10) (width 0.2) (layer "{side}") (net "/B"))'
            routed = ns.parse_board(board(side, pieces + wire + wire2))
            parts = [ss.part_row(link)]
            ss.check_side(routed, side)
            self.assertEqual(ss.open_pins(original, routed, [link], parts), {})
            with self.assertRaisesRegex(ValueError, "Incorrect part"):
                ss.open_pins(original, routed, [link], [dict(parts[0], footprint="Other")])
            with self.assertRaisesRegex(ValueError, "Invalid net split"):
                ss.open_pins(original, routed, [dict(link, moved_pin=["R9", "2"])], parts)
            with self.assertRaisesRegex(ValueError, "incorrect footprint"):
                ss.open_pins(original, original, [link], parts)
            misplaced = ns.parse_board(board(side, pieces.replace("(at 8 10)", "(at 9 10)")))
            with self.assertRaisesRegex(ValueError, "terminal location"):
                ss.open_pins(original, misplaced, [link], parts)
            with self.assertRaisesRegex(ValueError, "pin changes"):
                ss.open_pins(original, routed, [], [])
            for missing in ([], [dict(parts[0], fitted=False)]):
                self.assertEqual(ss.open_pins(original, routed, [link], missing), {"/A": 1})
            broken = ns.parse_board(board(side, pieces + wire))
            self.assertEqual(ss.open_pins(original, broken, [link], parts), {"/A": 1})
            for bad in (wire.replace(side, other),
                        '(via (at 2 10) (size 1) (drill 0.5) (layers "F.Cu" "B.Cu") (net "/A"))'):
                with self.assertRaisesRegex(ValueError, "via or a track"):
                    ss.check_side(ns.parse_board(board(side, pieces + bad)), side)

    def test_trial_order_and_limit(self):
        plan = recipe("F.Cu")
        input_board = ns.parse_board(board("F.Cu", footprint("F.Cu", "JP1", 2, 2, [(0, 0, "/HR_JP2")])))
        assignments = list(ss._assignments(input_board, plan))
        self.assertEqual(assignments[0], [])
        self.assertEqual(len(assignments), 1 + plan["limit"])
        first = assignments[1][0]
        self.assertEqual(first["reference"], "JP3")
        self.assertEqual(first["length_um"], 4000)
        self.assertEqual(len({tuple(a[0]["terminals"][0]["at_nm"]) for a in assignments[1:]}), 4)
        longer = dict(first, length_um=10000)
        self.assertLess(ss.score({}, [first, longer]), ss.score({"/A": 1}, []))
        self.assertLess(ss.score({}, [longer]), ss.score({}, [first, first]))
        self.assertLess(ss.score({}, [first]), ss.score({}, [longer]))
        self.assertEqual(list(ss._assignments(input_board, dict(plan, parts=[]))), [[]])
        other = dict(plan["splits"][0], net="/B", moved_pin=["R2", "2"])
        both = dict(plan, limit=40, splits=plan["splits"] + [other])
        links = next(a for a in ss._assignments(input_board, both) if len(a) == 2)
        self.assertEqual([link["reference"] for link in links], ["JP3", "JP4"])
        self.assertEqual([link["terminals"][1]["net"] for link in links], ["/HR_JP3", "/HR_JP4"])

    def test_clearance_and_outline(self):
        plan = recipe("F.Cu")
        pads = footprint("F.Cu", "R2", 6.85, 10, [(0, 0, "/A"), (10, 0, "/A")])
        original = ns.parse_board(board("F.Cu", pads))
        link = next(ss.trials(original, plan))[0]
        boxes = ss.obstacles(original)
        self.assertFalse(ss.clear(original, boxes, link))
        self.assertTrue(ss.clear(original, boxes, dict(link, clearance_um=0)))
        self.assertFalse(ss.clear(original, boxes, dict(link, clearance_um=0)))
        for site in ([0, 0], [10000, 500]):
            edge = next(ss.trials(original, dict(plan, sites_um=[site])))[0]
            self.assertFalse(ss.clear(original, [], edge))
        court = '(fp_rect (start 1.5 -1) (end 3 1) (layer "F.CrtYd") (stroke (width 0.05) (type solid)))'
        with_court = ns.parse_board(board("F.Cu", pads[:-1] + court + ")"))
        self.assertFalse(ss.clear(with_court, ss.obstacles(with_court), dict(link, clearance_um=0)))

    def test_refuse_unusable_input(self):
        plan = recipe("F.Cu")
        original = ns.parse_board(board("F.Cu", footprint("F.Cu", "R2", 2, 2, [(0, 0, "/A"), (2, 0, "/A")])))
        root = ns.parse_sexpr('(kicad_sch (label "A" (at 101.6 46.99 0)))')[0]
        ss.validate(original, root, plan)
        with self.assertRaisesRegex(ValueError, "Copper graphics"):
            ss.validate(ns.parse_board(board("F.Cu", '(gr_line (layer "B.Cu"))')), root, plan)
        with self.assertRaisesRegex(ValueError, "single schematic"):
            ss.validate(original, ns.parse_sexpr("(kicad_sch (sheet))")[0], plan)
        for changes in (dict(side="In1.Cu"), dict(side="B.Cu"), dict(extra=True), dict(limit=0),
                        dict(limit=True), dict(parts=plan["parts"] * 2), dict(sites_um=[[0.5, 0]]), dict(parts={}),
                        dict(splits=plan["splits"] * 2), dict(splits=[dict(plan["splits"][0], label_um=[0, 0])])):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                ss.validate(original, root, dict(plan, **changes))


ROUTER = os.environ.get("KR_ROUTER")


def fixture(folder, side, cross=True):
    spec = {"schema_version": 1, "project_name": "test", "root_sheet": {
        "file_name": "test.kicad_sch",
        "symbols": [dict(lib_id="Device:R", reference=ref, value="10k", footprint="Pads",
                         x_mm=x, y_mm=50.8) for ref, x in (("R1", 50.8), ("R2", 101.6))],
        "labels": [dict(text=name, x_mm=x, y_mm=y)
                   for x in (50.8, 101.6) for name, y in (("A", 46.99), ("B", 54.61))]}}
    recipe = folder / "input.json"
    recipe.write_text(json.dumps(spec), encoding="utf-8")
    ss.run(ROUTER, "--sch-create", recipe, "--sch-out", folder)
    root = ns.parse_sexpr((folder / "test.kicad_sch").read_text(encoding="utf-8"))[0]
    r1 = [(1.05, 10, "/A"), (10, 1.05, "/B")]
    r2 = [(18.95, 10, "/A"), (10, 18.95, "/B")] if cross else [(10, 18.95, "/A"), (18.95, 10, "/B")]
    text = board(side, footprint(side, "R1", 0, 0, r1, ss.symbol_id(root, "R1")) +
                 footprint(side, "R2", 0, 0, r2, ss.symbol_id(root, "R2")))
    path = folder / "test.kicad_pcb"
    path.write_text(text, encoding="utf-8")
    return path


class LiveTests(unittest.TestCase):
    def setUp(self):
        if not ROUTER or not shutil.which("kicad-cli"):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Set KR_ROUTER and install KiCad.")
            self.skipTest("Set KR_ROUTER and install KiCad.")
        self.assertEqual(ss.run("kicad-cli", "version").strip(), "10.0.9")

    def test_kicad_artwork_roundtrip(self):
        try:
            import pcbnew
        except ImportError:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                raise
            self.skipTest("Install the KiCad Python module for the board round trip.")
        self.assertTrue(pcbnew.GetBuildVersion().startswith("10.0.9"))
        for side, other in (("F.Cu", "B.Cu"), ("B.Cu", "F.Cu")):
            with tempfile.TemporaryDirectory() as temp:
                root = Path(temp)
                pcb = fixture(root, side, cross=False)
                original = pcb.read_bytes()
                for kind in ("reference", "target", "dimension", "legal"):
                    with self.subTest(side=side, kind=kind):
                        pcb.write_bytes(original)
                        design = pcbnew.LoadBoard(str(pcb))
                        layer = design.GetLayerID("F.Fab" if kind == "legal" else other)
                        start = pcbnew.VECTOR2I(4000000, 4000000)
                        if kind in ("reference", "legal"):
                            field = design.FindFootprintByReference("R1").Reference()
                            field.SetLayer(layer)
                            field.SetVisible(True)
                            field.SetPosition(start)
                        if kind in ("target", "legal"):
                            target = pcbnew.PCB_TARGET(design)
                            target.SetLayer(layer)
                            target.SetPosition(start)
                            target.SetSize(1300000)
                            target.SetWidth(120000)
                            design.Add(target)
                        if kind in ("dimension", "legal"):
                            dimension = pcbnew.PCB_DIM_CENTER(design)
                            dimension.SetLayer(layer)
                            dimension.SetStart(start)
                            dimension.SetEnd(pcbnew.VECTOR2I(5000000, 4000000))
                            design.Add(dimension)
                        self.assertTrue(pcbnew.SaveBoard(str(pcb), design))
                        saved = pcbnew.LoadBoard(str(pcb))
                        out = root / kind
                        if kind == "legal":
                            ss.solve(ROUTER, pcb, recipe(side), out)
                            saved = pcbnew.LoadBoard(str(out / pcb.name))
                        if kind in ("reference", "legal"):
                            field = saved.FindFootprintByReference("R1").Reference()
                            self.assertTrue(field.IsVisible())
                            self.assertEqual(field.GetLayer(), layer)
                        classes = {item.GetClass() for item in saved.GetDrawings() if item.GetLayer() == layer}
                        if kind in ("target", "legal"):
                            self.assertIn("PCB_TARGET", classes)
                        if kind in ("dimension", "legal"):
                            self.assertIn("PCB_DIM_CENTER", classes)
                        if kind != "legal":
                            with self.assertRaisesRegex(ValueError, "empty plot"):
                                ss.check_plots(pcb, ["F.Cu", "B.Cu"], side, root)
                            with self.assertRaisesRegex(ValueError, "Copper graphics"):
                                ss.solve(ROUTER, pcb, recipe(side), out)
                            self.assertFalse(out.exists())

    def test_reject_copper_after_import(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            pcb = fixture(folder, "F.Cu", cross=False)
            out = folder / "result"
            import_session = ns.import_ses_text

            def contaminated(*args):
                result = import_session(*args)
                return result.replace('(layer "F.Fab") (hide yes)', '(layer "B.Cu")', 1)

            with patch.object(ns, "import_ses_text", contaminated), self.assertRaisesRegex(ValueError, "Copper graphics"):
                ss.solve(ROUTER, pcb, recipe("F.Cu"), out)
            self.assertFalse(out.exists())

    def test_crossovers_and_blocked_sites(self):
        for side in ("F.Cu", "B.Cu"):
            with self.subTest(side=side), tempfile.TemporaryDirectory() as temp:
                folder = Path(temp)
                plan = recipe(side)
                pcb = fixture(folder, side)
                initial = pcb.read_bytes()
                with self.assertRaisesRegex(ValueError, "session cannot add parts"):
                    ss.solve(ROUTER, pcb, plan, folder / "only.ses")
                out = folder / "out"
                case = folder / "case.json"
                case.write_text(json.dumps(plan), encoding="utf-8")
                self.assertEqual(ss.main([str(pcb), str(case), str(out), "--router", ROUTER]), 0)
                report = json.loads((out / "report.json").read_text(encoding="utf-8"))
                self.assertEqual(report["attempts"][0]["score"], [1, 0, 0])
                self.assertEqual(report["open_connections"], 0)
                self.assertEqual(report["empty_copper_plots"], ["B.Cu" if side == "F.Cu" else "F.Cu"])
                self.assertEqual(report["omitted"], {"JP1": {"/A": 1}})
                self.assertEqual(report["total_length_um"], 4000)
                self.assertEqual(len(report["jumpers"]), 1)
                link = report["jumpers"][0]
                self.assertEqual(link["terminals"], [
                    dict(pin="1", net="/A", at_nm=[8000000, 10000000]),
                    dict(pin="2", net="/HR_JP1", at_nm=[12000000, 10000000])])
                self.assertEqual(pcb.read_bytes(), initial)
                self.assertEqual(ss.drc(out / pcb.name, folder / "check.json"), ([], 0))
                sheet = ns.parse_sexpr((out / "test.kicad_sch").read_text(encoding="utf-8"))[0]
                jp = next(s for s in sheet.find_all("symbol") if ns._footprint_reference(s) == "JP1")
                self.assertEqual(jp.find("lib_id").atom(1), "HyperRoute:InsulatedJumper")
                original = ns.parse_board(initial.decode())
                routed = ns.parse_board((out / pcb.name).read_text(encoding="utf-8"))
                self.assertTrue(routed["tracks"])
                ss.check_side(routed, side)
                parts = ss.read_parts(out / "parts.csv")
                self.assertEqual(len(parts), 3)
                self.assertIn(ss.part_row(link), parts)
                self.assertEqual(ss.open_pins(original, routed, [link], parts), {})
                self.assertEqual(ss.open_pins(original, routed, [link], []), {"/A": 1})
                if side == "F.Cu":
                    repeat = folder / "repeat"
                    ss.solve(ROUTER, pcb, plan, repeat)
                    names = {"test.kicad_pcb", "test.kicad_sch", "parts.csv", "report.json"}
                    self.assertEqual({f.name for f in repeat.iterdir()}, names)
                    for name in names:
                        self.assertEqual((out / name).read_bytes(), (repeat / name).read_bytes(), name)

                # Put pin 1 on R1.1. The one allowed trial must leave the net open.
                blocked = dict(plan, sites_um=[[3050, 10000]], limit=1)
                result = ss.solve(ROUTER, pcb, blocked, folder / "blocked")
                self.assertEqual(result["attempts"][1]["status"], "blocked")
                self.assertEqual(result["open_connections"], 1)
                self.assertEqual(result["jumpers"], [])
                self.assertEqual(len(ss.read_parts(folder / "blocked" / "parts.csv")), 2)
                self.assertEqual(ss.drc(folder / "blocked" / pcb.name, folder / "check.json"), ([], 1))

                fixture(folder, side, cross=False)
                result = ss.solve(ROUTER, pcb, plan, folder / "plain")
                self.assertEqual(len(result["attempts"]), 1)
                self.assertEqual(result["jumpers"], [])
                self.assertEqual(result["open_connections"], 0)
                self.assertEqual(ss.drc(folder / "plain" / pcb.name, folder / "check.json"), ([], 0))
                plain = ns.parse_board((folder / "plain" / pcb.name).read_text(encoding="utf-8"))
                ss.check_side(plain, side)


def recipe(side):
    return dict(side=side, limit=4, sites_um=[[10000, 10000]],
                parts=[dict(footprint=f"Insulated_{length}", length_um=length,
                            pad_um=1000, clearance_um=250) for length in (6000, 4000)],
                splits=[dict(net="/A", moved_pin=["R2", "1"], label_um=[101600, 46990],
                             symbol_um=[152400, 50800])])


if __name__ == "__main__":
    unittest.main()
