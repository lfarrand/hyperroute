# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Synthetic panels for item 487."""
import contextlib
import csv
import hashlib
import xml.etree.ElementTree as ET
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
import panel_build as panel
from kicad_noswig import parse_sexpr


def board(right=25):
    return f"""(kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user)
         (17 "Dwgs.User" user) (25 "Edge.Cuts" user) (31 "F.CrtYd" user) (35 "F.Fab" user))
 (footprint "Conn" (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000000001") (at 15 15)
   (property "Reference" "U1" (at 0 0 0) (layer "F.Fab") (hide yes)
      (uuid "00000000-0000-4000-8000-000000000002"))
   (pad "1" smd circle (at -2 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "GND")
      (uuid "00000000-0000-4000-8000-000000000003"))
   (pad "2" smd circle (at 2 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "GND")
      (uuid "00000000-0000-4000-8000-000000000004")))
 (gr_rect (start 5 5) (end {right} 25) (stroke (width 0.1) (type solid)) (fill no)
   (layer "Edge.Cuts") (uuid "00000000-0000-4000-8000-000000000005"))
 (segment (start 13 15) (end 17 15) (width 0.25) (layer "F.Cu") (net "GND")
   (uuid "00000000-0000-4000-8000-000000000006")))"""


SCORE = dict(method="score", rail_um=8000, fiducial_um=1000, tool_hole_um=2000,
             copper_gap_um=500, part_gap_um=2500, score_width_um=400)
TABS = dict(SCORE, method="tabs", cutter_um=2000, tab_um=4000, drill_um=500, pitch_um=800)
del TABS["score_width_um"]


def polarized(family="QFN", height=20, rotation=0):
    text = board().replace('footprint "Conn"', f'footprint "{family}"')
    text = text.replace("(end 25 25)", f"(end 25 {height+5})")
    text = text.replace('(35 "F.Fab" user)', '(35 "F.Fab" user) (36 "B.Fab" user)')
    text = text.replace('(pad "1"', f'''(property "MPN" "{family}-1" (at 0 0) (layer "F.Fab") (hide yes)
        (uuid "{panel.uid("mpn")}")) (pad "1"''')
    return text.replace("(at 15 15)", f"(at 15 15 {rotation})")


def production():
    a = dict(source=0, revision="A", x_um=8000, y_um=0, rotation=0, flip=False,
             rows=2, columns=2, marks_um=[[3000, 3000]])
    b = dict(source=1, revision="B", x_um=50000, y_um=0, rotation=90, flip=True, rows=2)
    layout = dict(width_um=85000, height_um=40000, slots_um=[28000], instances=[a, b])
    return dict(TABS, method="production", score_width_um=400, layout=layout)


def database():
    path = Path(__file__).resolve().parents[1] / "fixtures" / "kr_cpl_orientations.json"
    return json.loads(path.read_bytes())


def make_panel(profile=None, table=None, boards=None):
    return panel.production(boards or [polarized(), polarized("Diode", 27)],
                            profile or production(), json.dumps(table or database()).encode(),
                            ["control.kicad_pcb", "power.kicad_pcb"])


class Production(unittest.TestCase):
    def test_quarter_turns_and_arbitrary_part_angles(self):
        for rotation, flip, position in [(0, False, (3, 5)), (90, False, (5, -3)),
                                         (180, False, (-3, -5)), (270, False, (-5, 3)),
                                         (90, True, (-5, -3)), (270, True, (5, 3))]:
            frame = panel.Frame((0, 0), rotation // 90, flip)
            self.assertEqual(frame.point((3, 5)), position)
            self.assertEqual(frame.point(position, True), (3, 5))
            profile = production()
            profile["layout"]["instances"][0].update(rotation=rotation, flip=flip)
            text, files = make_panel(profile, boards=[polarized(rotation=33.125), polarized("Diode", 27)])
            expected = (rotation + (-33.125 if flip else 33.125)) % 360
            fp = parse_sexpr(text)[0].find("footprint")
            self.assertEqual(fp.find("at").num(3), expected)
            self.assertEqual(fp.find("pad").find("at").num(3), rotation)
            cpl = list(csv.reader(io.StringIO(files[".cpl.csv"])))
            self.assertEqual(float(cpl[1][5]), ((180 - expected if flip else expected) + 90) % 360)

    def test_unmapped_has_no_rotation(self):
        table = database()
        table["entries"].pop()
        for data in (table, dict(table, entries=[dict(table["entries"][0], pin="K")])):
            _, files = make_panel(table=data)
            self.assertIn("orientation_unverified", files[".assembly.json"])
            self.assertIn("-67,-10,,bottom", files[".bottom.csv"])
            self.assertNotIn("P5_U1", files[".pins.svg"])
        for bad in (dict(table, schema_version=True), dict(table, entries=table["entries"] * 2),
                    dict(table, entries=[dict(table["entries"][0], offset_deg=45)]),
                    dict(table, bottom="unknown")):
            with self.assertRaises(ValueError):
                make_panel(table=bad)

    def test_offline_output_and_no_unverified_default(self):
        boards = [polarized(), polarized("Diode", 27)]
        with mock.patch("socket.socket.connect", side_effect=AssertionError("network access")), \
                mock.patch.object(panel, "run_hidden", side_effect=AssertionError("external process")):
            text, files = panel.production(boards, production(), None, ["a", "b"])
            self.assertEqual(panel.construct(boards, production()), text)
            self.assertEqual(json.loads(files[".assembly.json"])["orientations"], {})
            self.assertTrue(all(row[5] == "" for row in list(csv.reader(io.StringIO(files[".cpl.csv"])))[1:]))
            self.assertEqual(files[".assembly.json"].count("orientation_unverified"), 6)
            self.assertFalse(ET.fromstring(files[".pins.svg"]).findall("{*}g"))

    def test_export_stops_before_writing_any_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            a, b, out = (Path(tmp) / (n + ".kicad_pcb") for n in ("a", "b", "panel"))
            a.write_bytes(polarized().encode())
            b.write_bytes(polarized("Diode", 27).encode())
            with mock.patch.object(panel, "check_drc", side_effect=[None, None, ValueError("panel DRC")]):
                with self.assertRaisesRegex(ValueError, "panel DRC"):
                    panel.export([a, b], production(), out)
            self.assertEqual(list(Path(tmp).glob("panel.*")), [])
            out.with_suffix(".bom.csv").write_bytes(b"existing")
            with self.assertRaisesRegex(ValueError, "new assembly"):
                panel.export([a, b], production(), out)
            self.assertEqual(out.with_suffix(".bom.csv").read_bytes(), b"existing")

    def test_reject_cpl_damage(self):
        emit = panel.csv_text
        for before, after in (("-67,-10,", "-67,-10.001,"), ("180,bottom", "90,bottom"),
                              ("180,bottom", "180,top"), ("P5_U1", "P1_U1")):
            with mock.patch.object(panel, "csv_text", side_effect=lambda rows: emit(rows).replace(before, after)):
                with self.assertRaisesRegex(ValueError, "CPL"):
                    make_panel()

    def test_geometric_refusals(self):
        for change, reason in [
                (dict(x_um=49000), "overlap"), (dict(x_um=51000), "boundary"),
                (dict(y_um=100), "boundary"), (dict(rotation=45), "quarter"),
                (dict(marks_um=[[10000, 10000]]), "fiducial"),
                (dict(marks_um=[[100, 100]]), "near cut"), (dict(rows=1), "Unassigned")]:
            p = production()
            p["layout"]["instances"][1].update(change)
            with self.subTest(change=change), self.assertRaisesRegex(ValueError, reason):
                make_panel(p)
        p = production()
        p["layout"]["instances"][0]["x_um"] = 7000
        with self.assertRaisesRegex(ValueError, "Rail"):
            make_panel(p)
        p = production()
        p["layout"]["slots_um"] = [27000]
        with self.assertRaisesRegex(ValueError, "Mouse-bite"):
            make_panel(p)
        with self.assertRaisesRegex(ValueError, "V-score"):
            panel.cut_plan([(8, 0, 28, 20), (8, 20, 28, 40), (28, 0, 48, 40)], 56, 40, [],
                           dict(rail=8, cutter=2))
        with self.assertRaisesRegex(ValueError, "copper"):
            make_panel(boards=[polarized().replace("(start 13 15)", "(start 13 5.71)"), polarized("Diode", 27)])
        with self.assertRaisesRegex(ValueError, "stackup"):
            make_panel(boards=[s.replace("(general", "(setup (stackup (layer X))) (general")
                               for s in (polarized(), polarized("Diode", 27))])

    def test_symmetric_stack_and_bottom_fiducials(self):
        p = production()
        p["layout"]["instances"][1]["marks_um"] = [[3000, 3000]]
        stack = ('(setup (stackup (layer "F.Cu" (type "copper") (thickness 0.035)) '
                 '(layer "dielectric 1" (type "core") (thickness 1.53)) '
                 '(layer "B.Cu" (type "copper") (thickness 0.035)))) ')
        boards = [s.replace("(general", stack + "(general") for s in (polarized(), polarized("Diode", 27))]
        text, _ = make_panel(p, boards=boards)
        root, = parse_sexpr(text)
        mark, = [fp for fp in root.find_all("footprint") if fp.find("property").atom(2) == "LOCAL5"]
        self.assertEqual(mark.find("layer").atom(1), "B.Cu")
        self.assertEqual(mark.find("pad").find("layers").atom(1), "B.Cu")
        self.assertEqual(panel.xy(mark.find("at")), (74000000, 17000000))
        with self.assertRaisesRegex(ValueError, "Asymmetric stackup"):
            make_panel(p, boards=[b.replace("0.035", "0.07", 1) for b in boards])

    def test_rotated_rectangle_checks_all_corners(self):
        drawing = (f'(fp_rect (start -1 -7) (end 7 1) (stroke (width 0.1)) (layer "F.CrtYd") '
                   f'(uuid "{panel.uid("body")}"))')
        board_a = polarized(rotation=45).replace('(pad "1"', drawing + '(pad "1"')
        with self.assertRaisesRegex(ValueError, "part too near"):
            make_panel(boards=[board_a, polarized("Diode", 27)])

    def test_composite(self):
        text, files = make_panel()
        self.assertEqual((text, files), make_panel())
        audit = json.loads(files[".assembly.json"])
        self.assertEqual(len(audit["instances"]), 6)
        self.assertEqual(audit["instances"][4]["revision"], "B")
        digest = hashlib.sha256(polarized("Diode", 27).encode()).hexdigest()
        self.assertEqual(audit["instances"][4]["source_sha256"], digest)
        self.assertEqual(audit["parts"][4]["pin_nm"], [67000000, 12000000])
        self.assertTrue(all(p["status"] == "verified" for p in audit["parts"]))
        self.assertEqual(audit["orientations"]["sha256"], hashlib.sha256(json.dumps(database()).encode()).hexdigest())
        rows = list(csv.reader(io.StringIO(files[".cpl.csv"])))
        self.assertEqual(rows[1][3:], ["18", "-10", "90", "top"])
        self.assertEqual(rows[4][3:], ["40", "-30", "90", "top"])
        self.assertEqual(rows[5][3:], ["-67", "-10", "180", "bottom"])
        self.assertEqual(rows[6][3:], ["-67", "-30", "180", "bottom"])
        self.assertEqual(len(files[".top.csv"].splitlines()), 5)
        self.assertEqual(len(files[".bottom.csv"].splitlines()), 3)
        self.assertIn('top,4,"P1_U1,P2_U1,P3_U1,P4_U1"', files[".bom.csv"])
        self.assertIn('bottom,2,"P5_U1,P6_U1"', files[".bom.csv"])
        svg = ET.fromstring(files[".pins.svg"])
        self.assertEqual(len(svg.findall("{*}g")), 6)
        self.assertIn("P5_U1 bottom pin 1 180 deg", files[".pins.svg"])
        root, = parse_sexpr(text)
        refs = [p.find("property").atom(2) for p in root.find_all("footprint")]
        self.assertEqual(sum(r.startswith("MB") for r in refs), 24)
        self.assertEqual(sum(r.startswith("LOCAL") for r in refs), 4)
        self.assertEqual(root.find_all("segment")[4].find("layer").atom(1), "B.Cu")
        self.assertEqual(panel.xy(root.find_all("segment")[4].find("start")), (67000000, 12000000))

    @unittest.skipUnless(shutil.which("kicad-cli") or os.environ.get("KR_REQUIRE_LIVE") == "1",
                         "Requires KiCad 10.0.9")
    def test_live_production(self):
        with tempfile.TemporaryDirectory() as tmp:
            a, b, out = (Path(tmp) / (n + ".kicad_pcb") for n in ("control", "power", "panel"))
            for path, source in ((a, polarized()), (b, polarized("Diode", 27))):
                path.write_bytes(source.encode())
                panel.run_hidden(["kicad-cli", "pcb", "drc", "--refill-zones", "--save-board",
                                  "--output", str(path.with_suffix(".rpt")), str(path)],
                                 capture_output=True, check=True)
            limits = Path(tmp) / "shop.json"
            limits.write_text(json.dumps(production()))
            limits.with_name("kr_cpl_orientations.json").write_text(json.dumps(database()))
            panel.main(["--limits", str(limits), "--output", str(out), str(a), str(b)])
            self.assertIn("-67,-10,180,bottom", out.with_suffix(".bottom.csv").read_text())
            panel.run_hidden(["kicad-cli", "pcb", "drc", "--refill-zones", "--save-board",
                              "--exit-code-violations", "--output", str(out.with_suffix(".rpt")), str(out)],
                             capture_output=True, check=True)
            root, = parse_sexpr(out.read_text())
            nets = sorted(n.atom(1) for n in panel.walk(root) if n.head == "net" and n.atom(1))
            self.assertEqual(nets, [f"P{i}/GND" for i in range(1, 7) for _ in range(3)])
            flipped = [fp for fp in root.find_all("footprint") if fp.find("layer").atom(1) == "B.Cu"]
            self.assertEqual(len(flipped), 2)
            for fp in flipped:
                value, = [p for p in fp.find_all("property") if p.atom(1) == "Value"]
                self.assertEqual(value.find("effects").find("justify").atom(1), "mirror")


class Panels(unittest.TestCase):
    def test_independent_circuits_and_ids(self):
        text = panel.construct([board(), board(), board(32)], SCORE)
        self.assertEqual(text, panel.construct([board(), board(), board(32)], SCORE))
        root, = parse_sexpr(text)
        self.assertEqual([t.find("net").atom(1) for t in root.find_all("segment")],
                         ["P1/GND", "P2/GND", "P3/GND"])
        for index, fp in enumerate(root.find_all("footprint")[:3], 1):
            self.assertEqual(fp.find("property").atom(2), f"P{index}_U1")
            self.assertEqual([p.find("net").atom(1) for p in fp.find_all("pad")], [f"P{index}/GND"] * 2)
        ids = [n.atom(1) for n in panel.walk(root) if n.head == "uuid"]
        self.assertGreater(len(ids), 15)
        self.assertEqual(len(ids), len(set(ids)))
        self.assertNotIn("00000000-0000-4000-8000-000000000001", ids)
        scores = [x for x in root.find_all("gr_line") if x.find("layer").atom(1) == "Dwgs.User"]
        self.assertEqual([x.find("start").num(1) for x in scores], [8, 28, 48, 75])
        self.assertTrue(all(x.find("end").num(2) == 20 for x in scores))

    def test_blocked_score_and_hole(self):
        for limits in (SCORE, TABS):
            for change, reason in [
                    (("(start 13 15)", "(start 5.8 15)"), "copper"),
                    (("(at 15 15)", "(at 9 15)"), "part"),
                    (('layer "F.Fab"', 'layer "B.Cu"'), "copper"),
                    (("(size 1 1)", "(size 15 15)"), "copper")]:
                with self.subTest(change=change, limits=limits), self.assertRaisesRegex(ValueError, reason):
                    panel.construct([board().replace(*change)] * 2, limits)
        # The score fits. The drill radius extends another 50 um.
        near = board().replace("(start 13 15)", "(start 5.85 15)")
        panel.construct([near], SCORE)
        with self.assertRaisesRegex(ValueError, "copper"):
            panel.construct([near], TABS)

    def test_no_export_on_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "in.kicad_pcb"
            out = Path(tmp) / "out.kicad_pcb"
            src.write_text(board())
            with mock.patch.object(panel, "check_drc", side_effect=ValueError("unconnected")):
                with self.assertRaisesRegex(ValueError, "unconnected"):
                    panel.export([src, src], SCORE, out)
            self.assertFalse(out.exists())
            with self.assertRaises(ValueError):
                panel.export([src], SCORE, src)
            src.with_suffix(".kicad_dru").write_text("(version 1)")
            with self.assertRaisesRegex(ValueError, "project rules"):
                panel.export([src], SCORE, out)
            self.assertFalse(out.exists())
            self.assertEqual(src.read_text(), board())

    def test_refuse_duplicate_limits(self):
        with tempfile.TemporaryDirectory() as tmp:
            profile = Path(tmp) / "shop.json"
            profile.write_text('{"rail_um":1000,"rail_um":500}')
            error = io.StringIO()
            with contextlib.redirect_stderr(error), self.assertRaises(SystemExit):
                panel.main(["--limits", str(profile), "--output", "panel.kicad_pcb", "a.kicad_pcb"])
            self.assertIn("Duplicate shop limit", error.getvalue())


    def test_stack_outline_and_unsupported_geometry(self):
        for other, message in [
                (board().replace("1.6", "0.8"), "stack"),
                (board().replace("(layers (0", '(layers (4 "In1.Cu" signal) (0'), "stack"),
                (board().replace("(general", "(setup (stackup (layer \"F.Cu\"))) (general"), "stack"),
                (board().replace("25 25", "25 30"), "heights"),
                (board().replace("gr_rect", "gr_line"), "rectangular"),
                (board().replace("(segment", "(zone"), "Unsupported"),
                (board().replace("smd circle", "smd custom"), "Unsupported"),
                (board().replace("size 1 1", "size 1 2"), "circular"),
                (board().replace("00000000-0000-4000-8000-000000000006", panel.uid("H1")), "reuses"),
                (board().replace("000000000006", "000000000005"), "UUID"),
                (board().replace('(net "GND")', "(net 1)"), "named net"),
                (board().replace("(at 15 15)", "(at 15 15 45)"), "orthogonal")]:
            with self.subTest(message=message), self.assertRaisesRegex(ValueError, message):
                panel.construct([board(), other], SCORE)
        with self.assertRaisesRegex(ValueError, "two board"):
            panel.construct([board(), board(27), board(32)], SCORE)

    @staticmethod
    def four_edges():
        points = [(5, 5), (25, 5), (25, 25), (5, 25)]
        lines = []
        for i, (x, y) in enumerate(points):
            a, b = points[i - 1]
            lines.append(f'(gr_line (start {x} {y}) (end {a} {b}) (layer "Edge.Cuts") '
                         f'(uuid "{panel.uid(str(100+i))}"))')
        text = board()
        return text[:text.index("(gr_rect")] + "".join(lines) + text[text.index("(segment"):]

    def test_outline_fields(self):
        for shop in (SCORE, TABS):
            plain = board().replace("(gr_rect", "(gr_rect (radius 0)")
            self.assertEqual(panel.construct([plain], shop), panel.construct([board()], shop))
            for text, shape in ((board(), "gr_rect"), (self.four_edges(), "gr_line")):
                for field in ("(radius 2.5)", "(angle 45)", "(mid 8 8)", "(radius 0) (radius 2)",
                              "(shape custom)", "(fill yes)", "(start 5 5)", "unexpected"):
                    with self.subTest(shop=shop, shape=shape, field=field), self.assertRaises(ValueError):
                        panel.construct([text.replace(shape, shape + " " + field, 1)], shop)
                with self.assertRaises(ValueError):
                    panel.construct([text.replace("(start 5 5)", "(start 5 5 90)")], shop)
            for field in ("(width 1)", "(radius 2.5)"):
                with self.assertRaises(ValueError):
                    panel.construct([board().replace("(stroke", "(stroke " + field)], shop)
            with self.assertRaises(ValueError):
                panel.construct([board().replace("(type solid)", "(type dash)")], shop)
            with self.assertRaises(ValueError):
                panel.construct([board().replace("(fill no)", "(fill yes)")], shop)

    def test_rounded_outline_stops_export(self):
        rounded = board().replace("(end 25 25)", "(end 25 25) (radius 2.5)")
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "rounded.kicad_pcb"
            source.write_bytes(rounded.encode())
            for shop in (SCORE, TABS):
                output = Path(tmp) / (shop["method"] + ".kicad_pcb")
                with self.subTest(shop=shop), mock.patch.object(panel, "check_drc") as drc:
                    with self.assertRaisesRegex(ValueError, "radius"):
                        panel.export([source, source], shop, output)
                    drc.assert_not_called()
                    self.assertEqual(source.read_bytes(), rounded.encode())
                    self.assertFalse(output.exists())

    def test_four_edges_via_and_rotated_part(self):
        via = f'(via (at 12 12) (size 1) (drill 0.4) (net "GND") (uuid "{panel.uid("via")}"))'
        text = self.four_edges().replace("(segment", via + "(segment")
        text = text.replace("(at 15 15)", "(at 15.000 15 90)").replace("smd circle", "thru_hole rect")
        text = text.replace("(size 1 1)", "(size 2 1) (drill 0.45)").replace("2 0)", "2 0 90)")
        result = panel.construct([text], TABS)
        self.assertIn('(via (at 17 7) (size 1) (drill 0.4) (net "P1/GND")', result)
        with self.assertRaisesRegex(ValueError, "copper"):
            panel.construct([text.replace("(at 12 12)", "(at 5.9 12)")], SCORE)
        line = f'(fp_line (start 0 -8) (end 0 1) (stroke (width 0.1)) (layer "F.CrtYd") (uuid "{panel.uid("c")}"))'
        with self.assertRaisesRegex(ValueError, "part"):
            panel.construct([text.replace('(pad "1"', line + '(pad "1"')], SCORE)

    def test_machine_limits_and_features(self):
        for limits in (dict(TABS, drill_um=800), dict(TABS, tab_um=2000), dict(TABS, cutter_um=6000),
                       dict(TABS, rail_um=3300, fiducial_um=2000),
                       dict(SCORE, rail_um=3000), dict(SCORE, fiducial_um=True), dict(SCORE, method="mill"),
                       dict(SCORE, part_gap_um=0), dict(TABS, cutter_um=700), dict(TABS, drill=500), {}):
            with self.subTest(limits=limits), self.assertRaises(ValueError):
                panel.construct([board()], limits)
        for field in TABS:
            with self.assertRaises(ValueError):
                panel.construct([board()], {k: v for k, v in TABS.items() if k != field})
        root, = parse_sexpr(panel.construct([board(), board(32)], TABS))
        self.assertEqual(len(root.find_all("gr_arc")), 12)
        features = {fp.find("property").atom(2): fp for fp in root.find_all("footprint")[2:]}
        self.assertEqual(sum(r.startswith("FID") for r in features), 4)
        self.assertEqual(sum(r.startswith("MB") for r in features), 36)
        self.assertEqual(features["H1"].find("pad").find("drill").atom(1), "2")
        self.assertEqual(features["H2"].find("at").atom(1), "65")
        self.assertEqual(features["FID1"].find("pad").find("size").atom(1), "1")
        self.assertTrue(all(f.find("pad").find("net") is None for f in features.values()))

    def test_inverse_check_rejects_damage(self):
        verify = panel.verify
        for old, new, reason in [('P2/GND', 'P1/GND', "Shared net"),
                                 ('(start 36 10)', '(start 37 10)', "differs"),
                                 ('(size 1 1)', '(size 2 1)', "differs"),
                                 (panel.uid("2/00000000-0000-4000-8000-000000000006"),
                                  panel.uid("1/00000000-0000-4000-8000-000000000006"), "Duplicate")]:
            def corrupt(text, copies):
                self.assertIn(old, text)
                verify(text.replace(old, new, 1), copies)
            with mock.patch.object(panel, "verify", corrupt), self.assertRaisesRegex(ValueError, reason):
                panel.construct([board(), board()], SCORE)

    def test_source_changed_during_check(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "in.kicad_pcb"
            out = Path(tmp) / "out.kicad_pcb"
            src.write_text(board())
            with mock.patch.object(panel, "check_drc", side_effect=lambda _: src.write_text(board(31))):
                with self.assertRaisesRegex(ValueError, "Source changed"):
                    panel.export([src], TABS, out)
            self.assertFalse(out.exists())
            self.assertEqual(src.read_text(), board(31))

    @unittest.skipUnless(shutil.which("kicad-cli") or os.environ.get("KR_REQUIRE_LIVE") == "1",
                         "Requires KiCad 10.0.9")
    def test_live_kicad(self):
        with tempfile.TemporaryDirectory() as tmp:
            a, b, out = (Path(tmp) / f"{name}.kicad_pcb" for name in ("a", "b", "panel"))
            limits = Path(tmp) / "limits.json"
            for path, right in ((a, 25), (b, 32)):
                path.write_text(board(right))
                panel.run_hidden(["kicad-cli", "pcb", "drc", "--refill-zones", "--save-board",
                                  "--output", str(path.with_suffix(".rpt")), str(path)],
                                 capture_output=True, check=True)
            snapshots = [a.read_bytes(), b.read_bytes()]
            for shop in (SCORE, TABS):
                limits.write_text(json.dumps(shop))
                panel.main(["--limits", str(limits), "--output", str(out), str(a), str(b), str(a)])
                self.assertEqual([a.read_bytes(), b.read_bytes()], snapshots)
                self.assertIn('"P3/GND"', out.read_text())
                # Check that KiCad itself kept three distinct pad and track nets.
                panel.run_hidden(["kicad-cli", "pcb", "drc", "--refill-zones", "--save-board",
                                  "--output", str(out.with_suffix(".rpt")), str(out)],
                                 capture_output=True, check=True)
                root, = parse_sexpr(out.read_text())
                nets = [n.atom(1) for n in panel.walk(root) if n.head == "net" and n.atom(1)]
                self.assertEqual(sorted(nets), [f"P{i}/GND" for i in range(1, 4) for _ in range(3)])
                ids = [n.atom(1) for n in panel.walk(root) if n.head == "uuid"]
                self.assertEqual(len(ids), len(set(ids)))
                out.unlink()
            a.write_text(board().replace("(end 17 15)", "(end 15 15)"))
            with self.assertRaisesRegex(ValueError, "KiCad DRC"):
                panel.export([a], SCORE, out)
            self.assertFalse(out.exists())
            a.write_text(board().replace("(end 25 25)", "(end 25 25) (radius 2.5)"))
            panel.run_hidden(["kicad-cli", "pcb", "drc", "--refill-zones", "--save-board",
                              "--exit-code-violations", "--output", str(a.with_suffix(".rpt")), str(a)],
                             capture_output=True, check=True)
            rounded = a.read_bytes()
            self.assertIn(b"(radius 2.5)", rounded)
            for shop in (SCORE, TABS):
                with self.assertRaisesRegex(ValueError, "radius"):
                    panel.export([a, a], shop, out)
                self.assertEqual(a.read_bytes(), rounded)
                self.assertFalse(out.exists())


if __name__ == "__main__":
    unittest.main()
