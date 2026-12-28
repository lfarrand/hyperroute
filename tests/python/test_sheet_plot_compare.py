# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the sheet identity, local defects, and the KiCad plot."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import sheet_plot_compare as tool

DOT = '<circle cx="10" cy="5" r="0.5" fill="black" stroke="none"/>'
WIRE = '<path d="M2 5 L15 5"/>'
PIN = '<path d="M16 3 L18 3"/>'
UNIT = '<g transform="translate(20 0) scale(-1 1)"><path d="M4 3 H2"/></g>'
INK = '<g fill="none" stroke="black" stroke-width="0.2">'
REGIONS = '<region kind="junction" x="10" y="5"/><region kind="pin" x="16" y="3"/>'
ROOT = "00000000-0000-4000-8000-000000000001"


def svg(marks, scale=1):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="20mm" height="10mm" '
            f'viewBox="0 0 {20*scale} {10*scale}"><g transform="scale({scale})">'
            + INK + marks + '</g></g></svg>')


def write(file, data):
    file.write_text(data, encoding="utf-8")
    return file


class Sheets(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.out = self.dir / "results"
        self.root = self.dir / "project.kicad_sch"
        self.scene = self.dir / "scene.xml"
        self.plots = self.dir / "plots.json"
        self.images = self.dir / "images.json"
        children = "".join(f'(sheet (uuid {uid}) (property "Sheetfile" "same.kicad_sch") '
                           f'(instances (project "project" (path "/ab" (page "{page}")))))'
                           for uid, page in (("c", 2), ("d", 3)))
        write(self.root, '(kicad_sch (uuid ab) (paper "User" 20 10)'
              '(sheet_instances (path "/" (page "1")))' + children + ')')
        write(self.dir / "same.kicad_sch", '(kicad_sch (uuid ee) (paper "User" 20 10))')
        self.rows = [dict(path=path, page=str(i), svg=f"{i}.svg")
                     for i, path in enumerate(("/ab", "/ab/c", "/ab/d"), 1)]
        write(self.plots, json.dumps(self.rows[::-1]))
        write(self.images, json.dumps([dict(r, svg="view.svg") for r in self.rows]))
        for row in self.rows:
            write(self.dir / row["svg"], svg(WIRE + DOT + PIN, 2))
        write(self.dir / "view.svg", svg(WIRE + DOT + UNIT))
        self.set_scene(WIRE + DOT + UNIT)

    def set_scene(self, last):
        nodes = []
        for row in self.rows:
            marks = last if row["page"] == "3" else WIRE + DOT + UNIT
            nodes.append(f'<sheet path="{row["path"]}" issues="0" texts="0">'
                         + REGIONS + INK + marks + '</g></sheet>')
        write(self.scene, "<scene>" + "".join(nodes[::-1]) + "</scene>")

    def check(self, status, *options, live=False):
        args = [str(self.root), str(self.out), "--scene", str(self.scene), *options]
        if not live:
            args.extend(["--plots", str(self.plots)])
        self.assertEqual(tool.main(args), ("pass", "fail", "incomplete").index(status))
        report = json.loads((self.out / "report.json").read_text(encoding="utf-8"))
        self.assertEqual(report["status"], status)
        return report

    def test_mirrored_unit_two_viewboxes_and_two_resolutions(self):
        for ppm in ("10", "20"):
            report = self.check("pass", "--pixels-per-mm", ppm)
            self.assertEqual(report["tolerance_mm"], 1/int(ppm))
            self.assertEqual([x["path"] for x in report["sheets"]], ["/ab", "/ab/c", "/ab/d"])
            for row in report["sheets"]:
                self.assertEqual((row["missing_fraction"], row["extra_fraction"]), (0, 0))
                self.assertEqual(row["pixels"], [20*int(ppm), 10*int(ppm)])
                self.assertEqual([r["status"] for r in row["regions"]], ["pass", "pass"])
            self.assertEqual(self.check("pass", "--images", str(self.images),
                                        "--pixels-per-mm", ppm), report)

    def test_only_the_last_instance_fails(self):
        for defect, channel, local in [
                (WIRE + UNIT, "missing", 0),
                (WIRE + DOT + UNIT + '<path d="M10 5 V8"/>', "extra", 0),
                (WIRE + DOT + '<path d="M16 3.4 H18"/>', "missing", 1)]:
            with self.subTest(defect=defect):
                self.set_scene(defect)
                rows = self.check("fail")["sheets"]
                self.assertEqual([r["status"] for r in rows], ["pass", "pass", "fail"])
                row = rows[-1]
                self.assertGreater(row[channel + "_fraction"], 0)
                self.assertGreater(row["regions"][local][channel], 0)
                self.assertEqual(row["regions"][local]["status"], "fail")
                self.assertEqual(row["regions"][1-local]["status"], "pass")
                png = (self.out / row["difference"]).read_bytes()
                self.assertEqual(png[1:4], b"PNG")
                pixels = zlib.decompress(png.split(b"IDAT", 1)[1])
                self.assertEqual(pixels.count(1), row["missing"])
                self.assertEqual(pixels.count(2), row["extra"])
                if local == 1:
                    self.assertGreater(row["extra_fraction"], 0)
                else:
                    self.assertEqual(row["extra" if channel == "missing" else "missing"], 0)

    def test_one_pixel_boundary_and_small_extra_mark(self):
        self.set_scene(WIRE + DOT + '<path d="M16 3.1 H18"/>')
        self.check("pass")
        self.check("fail", "--tolerance-px", "0")
        self.set_scene(WIRE + DOT + UNIT + '<rect x="10" y="5.7" width=".1" height=".1" '
                       'fill="black" stroke="none"/>')
        row = self.check("fail")["sheets"][-1]
        self.assertEqual(row["extra"], 1)
        self.assertEqual(row["regions"][0]["extra"], 1)

    def test_identity_before_marks(self):
        for rows, reason in [(self.rows[:-1], "Absent"),
                             (self.rows + self.rows[-1:], "Ambiguous"),
                             (self.rows[:-1] + [dict(self.rows[-1], page="4")], "Incorrect"),
                             (self.rows[:-1] + [dict(self.rows[-1], path="/ab/e")], "Incorrect")]:
            write(self.plots, json.dumps(rows))
            row = self.check("incomplete")["sheets"][-1]
            self.assertIn(reason, row["reason"])
            self.assertNotIn("difference", row)
        write(self.plots, json.dumps(self.rows))
        for bad in [svg("").replace("20mm", "21mm"), svg("").replace("0 0 20", "1 0 20"),
                    svg("").replace("0 0 20", "0 0 30"), "<g/>", "<svg>"]:
            write(self.dir / "3.svg", bad)
            self.assertEqual(self.check("incomplete")["sheets"][-1]["status"], "incomplete")

    def test_ambiguous_hierarchy_or_scene_and_missing_file(self):
        original = self.scene.read_text()
        for bad in [original.replace("/ab/d", "/ab/c"), original.replace('issues="0"', 'issues="1"'),
                    original.replace('texts="0"', 'texts="1"')]:
            write(self.scene, bad)
            self.check("incomplete")
        write(self.scene, original)
        (self.dir / "3.svg").unlink()
        self.check("incomplete")
        text = self.root.read_text()
        for bad in [text.replace('"3"', '"2"'), text.replace('(page "3")', ''),
                    text.replace('same.kicad_sch', 'project.kicad_sch'), "(bad)"]:
            write(self.root, bad)
            self.check("incomplete")

    def test_ink_and_transforms(self):
        def marks(data):
            return tool.raster(ET.fromstring(svg(data)), 10, 200, 100)
        self.assertEqual(marks('<title>plot</title><text opacity="0">A</text>'
                               '<g style="stroke:black;fill:none;stroke-width:0.2;">'
                               '<polyline points="16,3 18,3"/></g>'), marks(PIN))
        self.assertEqual(marks('<line x1="16" y1="3" x2="18" y2="3"/>'), marks(PIN))
        self.assertEqual(marks('<path d="m16 3h2 m-2 0l2 0"/>'), marks(PIN))
        self.assertEqual(marks('<path transform="rotate(90 16 3)" d="M16 3v-2"/>'), marks(PIN))
        self.assertEqual(marks('<path d="M6 4 A1 1 0 0 1 4 4 a1 1 0 0 1 2 0"/>'),
                         marks('<circle cx="5" cy="4" r="1"/>'))
        self.assertEqual(marks('<polygon points="1,1 2,1 2,2"/>'), marks('<path d="M1 1L2 1 2 2Z"/>'))
        self.assertFalse(marks(DOT + '<circle cx="10" cy="5" r="1" fill="white" stroke="none"/>'))
        self.assertFalse(marks('<text fill-opacity="0" stroke-opacity="0">A</text>'))
        for bad in ['<text>A</text>', '<path d="M1 1 Q1 1 2 2"/>',
                    '<g transform="skewX(1)"/>', '<g transform="scale(1 2)"/>']:
            with self.assertRaises(ValueError):
                marks(bad)

    def test_export_one_page_at_a_time(self):
        def command(args, **kwargs):
            if args[-1] == "version":
                return subprocess.CompletedProcess(args, 0, b"10.0.9\n")
            self.assertEqual(args[1:4], ["sch", "export", "svg"])
            page = args[args.index("--pages")+1]
            folder = Path(args[args.index("-o")+1])
            if page != "2":
                shutil.copyfile(self.dir / (page+".svg"), folder / "plot.svg")
            if page == "3":
                shutil.copyfile(folder / "plot.svg", folder / "second.svg")
        with patch.object(tool.subprocess, "run", side_effect=command):
            rows = self.check("incomplete", live=True)["sheets"]
            self.assertEqual(rows[0]["status"], "pass")
            self.assertIn("Absent", rows[1]["reason"])
            self.assertIn("Ambiguous", rows[2]["reason"])
        with patch.object(tool.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, b"9")):
            self.assertIn("10.0.9", self.check("incomplete", live=True)["reason"])
        with patch.object(tool.subprocess, "run", side_effect=subprocess.CalledProcessError(
                1, "kicad-cli", stderr=b"Cannot read sheet")):
            self.assertIn("Cannot read sheet", self.check("incomplete", live=True)["reason"])


class LivePlot(unittest.TestCase):
    def test_native_mirrored_unit_on_repeated_sheets(self):
        viewer = os.environ.get("KR_SHEET_SCENE")
        if not viewer:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Set KR_SHEET_SCENE.")
            self.skipTest("Build kr_sheet_plot_scene to check the native model.")
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder)
            children = "".join(f'''(sheet (at {x} 1) (size 4 4) (uuid {uid})
                (property "Sheetname" "{uid}" (hide yes))
                (property "Sheetfile" "child.kicad_sch" (hide yes))
                (instances (project "project" (path "/ab" (page "{page}")))))'''
                               for x, uid, page in [(1, "c", 2), (8, "d", 3)])
            root = write(out / "project.kicad_sch", '(kicad_sch (uuid ab) (paper "User" 20 10)'
                         '(sheet_instances (path "/" (page "1")))' + children + ')')
            write(out / "child.kicad_sch", '''(kicad_sch (uuid ee) (paper "User" 20 10)
              (lib_symbols (symbol "Test" (pin_names (hide yes)) (pin_numbers (hide yes))
                (symbol "Test_1_1" (pin input line (at 4 0 180) (length 2)
                  (name "IN") (number "1")))))
              (symbol (lib_id "Test") (at 20 3 0) (mirror y) (uuid aa)
                (instances (project "project"
                  (path "/ab/c" (reference "U1") (unit 1))
                  (path "/ab/d" (reference "U2") (unit 1))))))''')
            write(out / "root.svg", svg('<rect x="1" y="1" width="4" height="4"/>'
                                        '<rect x="8" y="1" width="4" height="4"/>'))
            write(out / "pin.svg", svg(PIN))
            rows = [dict(path="/ab", page="1", svg="root.svg"),
                    dict(path="/ab/c", page="2", svg="pin.svg"),
                    dict(path="/ab/d", page="3", svg="pin.svg")]
            plots = write(out / "plots.json", json.dumps(rows))
            code = tool.main([str(root), str(out), "--viewer", viewer, "--plots", str(plots)])
            report = json.loads((out / "report.json").read_text(encoding="utf-8"))
            self.assertEqual(code, 0, report)
            for row in report["sheets"][1:]:
                self.assertEqual(row["regions"][0]["at_mm"], [16, 3])

    def test_kicad_10_plot_against_viewer(self):
        viewer = os.environ.get("KR_SHEET_SCENE")
        if not viewer or not shutil.which("kicad-cli"):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Set KR_SHEET_SCENE and supply kicad-cli 10.0.9.")
            self.skipTest("The live check requires kr_sheet_plot_scene and KiCad 10.0.9.")
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder)
            file = write(out / "test.kicad_sch", f'''(kicad_sch
              (version 20250114) (generator "eeschema") (uuid "{ROOT}")
              (paper "A4") (lib_symbols)
              (wire (pts (xy 20 30) (xy 30 30)) (stroke (width 0.1524) (type solid))
                (uuid "00000000-0000-4000-8000-000000000002"))
              (wire (pts (xy 30 30) (xy 40 30)) (stroke (width 0.1524) (type solid))
                (uuid "00000000-0000-4000-8000-000000000004"))
              (wire (pts (xy 30 30) (xy 30 40)) (stroke (width 0.1524) (type solid))
                (uuid "00000000-0000-4000-8000-000000000005"))
              (junction (at 30 30) (diameter 1.016) (color 0 0 0 0)
                (uuid "00000000-0000-4000-8000-000000000003"))
              (sheet_instances (path "/" (page "1"))))''')
            code = tool.main([str(file), str(out), "--viewer", viewer])
            report = json.loads((out / "report.json").read_text(encoding="utf-8"))
            self.assertEqual(code, 0, report)
            row, = report["sheets"]
            self.assertEqual(row["path"], "/" + ROOT)
            self.assertEqual(row["regions"][0]["kind"], "junction")
            self.assertEqual((row["missing"], row["extra"]), (0, 0))
            # Remove the dot from the display only. Keep the KiCad source.
            scene = ET.fromstring(subprocess.check_output([viewer, str(file)]))
            dot, = scene.findall(".//circle")
            group, = scene.findall(".//g[circle]")
            group.remove(dot)
            xml = out / "defect.xml"
            ET.ElementTree(scene).write(xml)
            code = tool.main([str(file), str(out), "--scene", str(xml)])
            report = json.loads((out / "report.json").read_text(encoding="utf-8"))
            self.assertEqual(code, 1, report)
            self.assertGreater(report["sheets"][0]["regions"][0]["missing"], 0)


if __name__ == "__main__":
    unittest.main()
