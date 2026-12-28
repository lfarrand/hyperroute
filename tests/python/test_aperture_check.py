#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 446. Compare four independent X2 images with a native board."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


BOARD = """(kicad_pcb (version 20260206) (generator "pcbnew")
(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (13 "F.Paste" user "F.Paste") (15 "B.Paste" user "B.Paste") (1 "F.Mask" user "F.Mask") (3 "B.Mask" user "B.Mask"))
(setup (pad_to_mask_clearance 0.05) (pad_to_paste_clearance -0.01) (pad_to_paste_clearance_ratio -0.1) (tenting front))
(footprint "test" (layer "B.Cu") (at 30 40 90)
(property "Reference" "U1" (at 0 0) (layer "B.SilkS"))
(solder_paste_margin -0.02) (solder_paste_ratio -0.04)
(pad "1" smd trapezoid (at 2 0 90) (size 2 1) (rect_delta 0.4 0) (layers "B.Cu" "B.Paste" "B.Mask"))
(pad "2" smd roundrect (at 4 0 90) (size 2 1) (layers "B.Cu" "B.Paste" "B.Mask") (roundrect_rratio 0) (chamfer_ratio 0.25) (chamfer top_left bottom_right))
(pad "3" smd rect (at 6 0 90) (size 2 1) (layers "B.Cu" "B.Paste" "B.Mask") (solder_paste_margin_ratio 0) (solder_mask_margin 0))
(pad "4" thru_hole oval (at 8 0 90) (size 2 1) (drill 0.4 (offset 0.2 0.1)) (layers "*.Cu" "*.Mask"))
(pad "" smd rect (at 10 0 90) (size 1 1) (layers "F.Paste"))
(pad "6" smd circle (at 12 0 90) (size 1 1) (layers "B.Cu" "B.Mask" "B.Paste") (solder_paste_margin -0.6))
(pad "" smd rect (at 10 1.5 90) (size 1 1) (layers "F.Paste") (solder_paste_margin -0.25))
(pad "8" smd rect (at 10 0.75 90) (size 1 2.5) (layers "F.Cu" "F.Mask"))
(pad "7" smd roundrect (at 14 0 90) (size 2 1) (layers "B.Cu" "B.Paste" "B.Mask") (roundrect_rratio 0.25))
)
(footprint "front" (layer "F.Cu") (at 50 50)
(property "Reference" "U2" (at 0 0) (layer "F.SilkS"))
(pad "1" smd rect (at 0 0) (size 2 1) (layers "F.Cu" "F.Mask" "F.Paste"))
(pad "2" smd rect (at 5 0 30) (size 2 1) (layers "F.Cu" "F.Mask" "F.Paste")
 (solder_paste_margin_ratio -0.05) (solder_paste_margin 0) (solder_mask_margin 0))
)
(via (at 15 15) (size 1) (drill 0.4) (layers "F.Cu" "B.Cu"))
(via (at 17 15) (size 1) (drill 0.4) (layers "F.Cu" "B.Cu") (tenting (front no) (back yes)) (covering (front yes) (back no)))
)"""

FILES = {"F.Mask": ("Soldermask,Top", "gts"), "B.Mask": ("Soldermask,Bot", "gbs"),
         "F.Paste": ("Paste,Top", "gtp"), "B.Paste": ("Paste,Bot", "gbp")}


class Apertures(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.board = self.root / "unit.kicad_pcb"
        self.cmd = [os.environ["KR_ROUTER"], "--inspect-gerber", self.root, "--check-apertures", self.board]

    def check(self, code=0):
        proc = subprocess.run(self.cmd, capture_output=True, text=True, timeout=60)
        self.assertEqual(proc.returncode, code, proc.stderr + proc.stdout)
        data = json.loads(proc.stdout)
        self.assertEqual(data["status"], {0: "match", 2: "unknown", 3: "different"}[code])
        self.assertEqual([x["layer"] for x in data["layers"]], list(FILES))
        return {x["layer"]: x for x in data["layers"]}

    def write_plot(self, layer, body):
        function, suffix = FILES[layer]
        polarity = "Negative" if layer.endswith("Mask") else "Positive"
        path = self.root / f"unit.{suffix}"
        path.write_text(f"""%TF.FileFunction,{function}*%
%TF.FilePolarity,{polarity}*%
%TF.SameCoordinates,Original*%
%FSLAX46Y46*%
%MOMM*%
%LPD*%
{body}
M02*
""")
        return path

    def simple(self):
        self.board.write_text("""(kicad_pcb (version 20260206)
(layers (0 "F.Cu" signal) (2 "B.Cu" signal))
(footprint "split" (layer "F.Cu") (at 10 10)
(property "Reference" "P1")
(pad "" smd rect (at -0.5 0) (size 2 1) (layers "F.Paste"))
(pad "" smd rect (at 0.5 0) (size 2 1) (layers "F.Paste"))))""")
        for layer in FILES:
            self.write_plot(layer, "")
        return "%ADD10R,3X1*%\nD10*\nX10000000Y-10000000D03*"

    def test_union_clear_and_restore(self):
        flash = self.simple()
        self.write_plot("F.Paste", flash)
        self.check()
        clear = flash + "\n%ADD11R,0.2X0.2*%\n%LPC*%\nD11*\nX10000000Y-10000000D03*"
        self.write_plot("F.Paste", clear)
        diff, = self.check(3)["F.Paste"]["differences"]
        self.assertEqual(diff["kind"], "missing")
        self.assertAlmostEqual(diff["area_um2"], 40000)
        self.assertEqual(diff["box_um"], [9900, 9900, 10100, 10100])
        self.assertEqual([p["pad_index"] for p in diff["sources"]], [0, 1])
        self.write_plot("F.Paste", clear + "\n%LPD*%\nX10000000Y-10000000D03*")
        self.check()

    def test_macro_clear_requires_complete_primitive(self):
        self.simple()

        def flash(block):
            self.write_plot("F.Paste", f"%AMCenter*21,1,3,1,0,0,0*{block}*%\n"
                            "%ADD10Center*%\nD10*\nX10000000Y-10000000D03*")

        for block in ("21,0,0.8,0.8,0,0", "21,0,0.8,0.8,0,0,0,0", "21,0,1/0,0.8,0,0,0",
                      "21,0,0,0.8,0,0,0", "1,0,0.8,0", "20,0,0.8,0,0,1,1", "99,0,1",
                      "4,0,3,0,0,1,0,1,1,0,1,0", "4,0,3,0,0,1,0,2,0,0,0,0"):
            with self.subTest(block=block):
                flash(block)
                layers = self.check(2)
                self.assertEqual([layers[name]["status"] for name in FILES], ["match", "match", "unknown", "match"])
        flash("21,0,0.8,0.8,0,0,0")
        diff, = self.check(3)["F.Paste"]["differences"]
        self.assertEqual(diff["kind"], "missing")
        self.assertAlmostEqual(diff["area_um2"], 640000)

    def test_precision_shift_and_unrelated_extra(self):
        flash = self.simple()
        self.write_plot("F.Paste", flash.replace("X10000000", "X10000001"))
        self.check()
        self.write_plot("F.Paste", flash.replace("X10000000", "X10000020") + "\nX20000000Y-5000000D03*")
        missing, extra, detached = self.check(3)["F.Paste"]["differences"]
        self.assertEqual(missing["sources"][0]["pad_index"], 0)
        self.assertEqual(extra["sources"][0]["pad_index"], 1)
        self.assertEqual(detached["sources"], [])
        self.assertEqual(detached["box_um"], [18500, 4500, 21500, 5500])

    def test_unknown_is_local(self):
        flash = self.simple()
        self.write_plot("F.Paste", flash)
        self.board.write_text(self.board.read_text().replace("smd rect", "smd custom"))
        self.write_plot("B.Mask", "%SRX2Y1I1J0*%")
        self.write_plot("F.Mask", "").unlink()
        paste = self.write_plot("B.Paste", "")
        paste.write_text(paste.read_text().replace("Paste,Bot", "Copper,L2,Bot"))
        result = self.check(2)
        for layer in result.values():
            self.assertEqual(layer["status"], "unknown")
            self.assertTrue(layer["reason"])

    def test_unsupported_artwork_and_duplicate_plot(self):
        self.write_plot("F.Paste", self.simple())
        self.board.write_text(self.board.read_text()[:-1] + '(gr_rect (layer "F.Mask"))'
                              '(segment (start 1 1) (end 2 2) (width 0.2) (layer "B.Cu") (solder_mask yes)))')
        (self.root / "other.gbp").write_text("")
        data = self.check(2)
        self.assertEqual(data["F.Mask"]["status"], "unknown")
        self.assertIn("track", data["B.Mask"]["reason"])
        self.assertEqual(data["B.Paste"]["status"], "unknown")
        self.assertEqual(data["F.Paste"]["status"], "match")

    def test_unknown_origin_and_unsupported_mask_web(self):
        self.write_plot("F.Paste", self.simple())
        self.board.write_text(self.board.read_text()[:-1] + "(setup (solder_mask_min_width 0.05)))")
        path = self.write_plot("B.Paste", "")
        path.write_text(path.read_text().replace("Original", "Other"))
        layers = self.check(2)
        self.assertEqual([layers[name]["status"] for name in FILES], ["unknown", "unknown", "match", "unknown"])

    def test_cli_requires_folder_and_board_only(self):
        for args in (self.cmd[:-1], self.cmd[:1] + self.cmd[3:], self.cmd + ["--report", self.board]):
            self.assertEqual(subprocess.run(args, capture_output=True, timeout=10).returncode, 64)
        self.assertFalse(self.board.exists())

    def plot(self, precision=6, board=BOARD):
        cli = shutil.which("kicad-cli")
        if not cli or subprocess.check_output([cli, "version"], text=True).strip() != "10.0.9":
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("This check requires KiCad 10.0.9")
            self.skipTest("This check requires KiCad 10.0.9")
        self.board.write_text(board)
        subprocess.run([cli, "pcb", "export", "gerbers", "--no-protel-ext", "--precision", str(precision),
                        "-l", ",".join(FILES), "-o", str(self.root), self.board], check=True, timeout=60)

    def test_kicad_roundrect_paste_radius(self):
        pads = []
        for ratio, margin in ((0.05, 0), (-0.05, 0), (0, 0.05), (0, -0.05), (-0.05, 0.07), (0.05, -0.03)):
            for size in ("2 1", "1 2", "1 1"):
                i = len(pads) + 1
                pads.append(f'(pad "{i}" smd roundrect (at {4*i} 0 33) (size {size}) (layers "B.Cu" "B.Paste") '
                            f'(roundrect_rratio 0.25) (solder_paste_margin {margin}) (solder_paste_margin_ratio {ratio}))')
        # A plain rectangle with positive margins follows a different rule.
        for size in ("2 1", "1 2"):
            i = len(pads) + 1
            pads.append(f'(pad "{i}" smd rect (at {4*i} 0 33) (size {size}) (layers "B.Cu" "B.Paste") '
                        '(solder_paste_margin_ratio 0.05))')
        board = (BOARD.split("(setup")[0] + '(setup) (footprint "unit" (layer "B.Cu") (at 10 10) '
                 '(property "Reference" "U1" (at 0 0) (layer "B.SilkS"))' + "\n".join(pads) + "))")
        for precision in (5, 6):
            with self.subTest(precision=precision):
                self.plot(precision, board)
                self.check()
                self.board.write_text(board.replace("roundrect_rratio 0.25", "roundrect_rratio 0.2", 1))
                diffs = self.check(3)["B.Paste"]["differences"]
                self.assertEqual(len(diffs), 4)
                for diff in diffs:
                    self.assertEqual(diff["kind"], "missing")
                    self.assertEqual(diff["sources"], [{"reference": "U1", "pad": "1", "pad_index": 0}])

    def test_kicad_oblique_round_corners_and_inherited_mask(self):
        board = BOARD.replace("14 0 90", "14 0 30").replace("8 0 90", "8 0 30")
        # Isolate pad 3. At the original pitch it touches the change on pad 2.
        board = board.replace("(at 6 0 90)", "(at 6 4 90)")
        board = board.replace("(solder_paste_ratio -0.04)", "(solder_paste_ratio -0.04) (solder_mask_margin 0.04)")
        self.plot(board=board)
        self.check()
        self.board.write_text(board.replace("solder_mask_margin 0.04", "solder_mask_margin 0.03"))
        layers = self.check(3)
        for layer in ("F.Mask", "B.Mask"):
            pads = {p["pad"] for d in layers[layer]["differences"] for p in d["sources"]}
            self.assertIn("4", pads)
            self.assertNotIn("3", pads)

    def test_kicad_both_faces_and_ratio(self):
        for precision in (5, 6):
            with self.subTest(precision=precision):
                self.plot(precision)
                layers = self.check()
                for layer in layers.values():
                    self.assertEqual(layer["precision_um"], 1000 / 10**precision)
                self.board.write_text(BOARD.replace("solder_paste_margin_ratio -0.05", "solder_paste_margin_ratio -0.1"))
                layers = self.check(3)
                diff, = layers["F.Paste"]["differences"]
                self.assertEqual(diff["kind"], "extra")
                self.assertEqual(diff["sources"], [{"reference": "U2", "pad": "2", "pad_index": 1}])
                self.assertAlmostEqual(diff["area_um2"], 340000, delta=5)

    def test_kicad_added_closed_pad_lost_split_window_and_via(self):
        self.plot()
        self.board.write_text(BOARD.replace("solder_paste_margin -0.6", "solder_paste_margin 0"))
        diff, = self.check(3)["B.Paste"]["differences"]
        self.assertEqual(diff["kind"], "missing")
        self.assertEqual(diff["sources"][0]["pad"], "6")
        self.board.write_text(BOARD)
        paste = self.root / "unit-F_Paste.gbr"
        paste.write_text(paste.read_text().replace("X31500000Y-30000000D03*", ""))
        mask = self.root / "unit-F_Mask.gbr"
        mask.write_text(mask.read_text().replace("X17000000Y-15000000D03*", ""))
        back = self.root / "unit-B_Paste.gbr"
        back.write_text(back.read_text().replace("M02*", "%ADD99C,0.6*%\nD99*\nX30000000Y-28000000D03*\nM02*"))
        layers = self.check(3)
        lost, = layers["F.Paste"]["differences"]
        self.assertEqual(lost["kind"], "missing")
        self.assertEqual(lost["box_um"], [31000, 29500, 32000, 30500])
        self.assertEqual(lost["sources"][0]["pad"], "")
        self.assertEqual(layers["F.Mask"]["differences"][0]["sources"], [{"via_index": 1}])
        extra, = layers["B.Paste"]["differences"]
        self.assertEqual(extra["kind"], "extra")
        self.assertEqual(extra["sources"][0]["pad"], "6")

    def test_kicad_same_center_wrong_shape(self):
        self.plot()
        self.board.write_text(BOARD.replace("(rect_delta 0.4 0)", "(rect_delta -0.4 0)"))
        layers = self.check(3)
        for face in ("B.Paste", "B.Mask"):
            diffs = layers[face]["differences"]
            self.assertEqual({d["kind"] for d in diffs}, {"extra", "missing"})
            for diff in diffs:
                self.assertEqual(diff["sources"][0]["pad"], "1")


if __name__ == "__main__":
    unittest.main()
