#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and live KiCad 10.0.9 parity tests for Item 371 (pad corners, smd_smd, mask openings, DSN comparator)."""
import contextlib
import importlib.util
import io
import json
import math
import os
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import dsn_compare as dc  # noqa: E402
import kicad_noswig as ns  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402


def _have_kicad():
    return importlib.util.find_spec("pcbnew") is not None and shutil.which("kicad-cli") is not None


ALL_SHAPES_BOARD = """(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (1 "F.Mask" user)
    (3 "B.Mask" user)
    (25 "Edge.Cuts" user)
  )
  (general (thickness 1.6))
  (setup
    (pad_to_mask_clearance 0.05)
    (solder_mask_min_width 0.1)
  )
  (gr_rect (start -20 -20) (end 140 100) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))
  (gr_circle (center 10 60) (end 10.3 60) (stroke (width 0.2) (type solid)) (fill no) (layer "F.Mask"))
  (gr_circle (center 15 60) (end 15.05 60) (stroke (width 0.2) (type solid)) (fill no) (layer "F.Mask"))
  (gr_poly (pts (xy 20 58) (xy 24 58) (xy 24 62) (xy 20 62)) (stroke (width 0.1) (type solid)) (fill yes) (layer "F.Cu"))
  (footprint "T:Front" (layer "F.Cu") (at 20 20 35)
    (property "Reference" "U1" (at 0 0 0) (layer "F.SilkS"))
    (fp_circle (center 0 -6) (end 0.3 -6) (stroke (width 0.2) (type solid)) (fill no) (layer "F.Mask"))
    (pad "1" smd rect (at 0 0 35) (size 1.2 0.8) (layers "F.Cu" "F.Mask") (net "N1"))
    (pad "2" smd roundrect (at 3 0 35) (size 1.0 0.8) (layers "F.Cu" "F.Mask") (roundrect_rratio 0.25) (net "N1"))
    (pad "3" smd roundrect (at 6 0 80) (size 2.0 1.2) (layers "F.Cu" "F.Mask") (roundrect_rratio 0.25) (net "N1"))
    (pad "4" smd roundrect (at 10 0 125) (size 4.0 2.0) (layers "F.Cu" "F.Mask") (roundrect_rratio 0.25) (net "N1"))
    (pad "5" smd roundrect (at 16 0 35) (size 2.0 1.0) (layers "F.Cu" "F.Mask") (roundrect_rratio 0.5) (net "N1"))
    (pad "6" smd roundrect (at 20 0 65) (size 2.0 1.2) (layers "F.Cu" "F.Mask") (roundrect_rratio 0.25) (chamfer_ratio 0.3) (chamfer top_left bottom_right) (net "N1"))
    (pad "7" smd roundrect (at 24 0 35) (size 2.0 1.0) (layers "F.Cu" "F.Mask") (roundrect_rratio 0.0) (chamfer_ratio 0.5) (chamfer top_left top_right bottom_right bottom_left) (net "N1"))
    (pad "8" smd circle (at 28 0 35) (size 1.6 1.6) (layers "F.Cu" "F.Mask") (net "N1"))
    (pad "9" thru_hole circle (at 32 0 65) (size 1.6 1.6) (drill 0.8 (offset 0.2 -0.1)) (layers "*.Cu" "*.Mask") (net "N1"))
    (pad "10" smd oval (at 36 0 35) (size 2.0 1.0) (layers "F.Cu" "F.Mask") (net "N1"))
    (pad "11" smd oval (at 40 0 65) (size 1.0 2.0) (layers "F.Cu" "F.Mask") (net "N1"))
    (pad "12" thru_hole oval (at 44 0 65) (size 2.0 1.0) (drill 0.6 (offset 0.2 0.1)) (layers "*.Cu" "*.Mask") (net "N1"))
    (pad "13" thru_hole roundrect (at 48 0 65) (size 2.0 1.2) (drill 0.5 (offset 0.3 -0.2)) (layers "*.Cu" "*.Mask") (roundrect_rratio 0.25) (chamfer_ratio 0.25) (chamfer bottom_left) (net "N1"))
    (pad "14" smd trapezoid (at 52 0 65) (size 2.0 1.0) (rect_delta 0.2 0.3) (layers "F.Cu" "F.Mask") (net "N1"))
    (pad "15" smd custom (at 56 0 35) (size 0.8 0.8) (layers "F.Cu" "F.Mask") (net "N1")
      (options (clearance outline) (anchor rect))
      (primitives
        (gr_poly (pts (xy -0.6 -0.4) (xy 0.6 -0.4) (xy 0.6 0.4) (xy -0.6 0.4)) (width 0) (fill yes))
      )
    )
  )
  (footprint "T:Back" (layer "B.Cu") (at 80 50 90)
    (property "Reference" "U2" (at 0 0 0) (layer "B.SilkS"))
    (pad "1" smd roundrect (at 0 0 120) (size 2.0 1.2) (layers "B.Cu" "B.Mask") (roundrect_rratio 0.25) (chamfer_ratio 0.3) (chamfer top_left) (net "N1"))
    (pad "2" thru_hole oval (at 4 0 135) (size 2.0 1.0) (drill 0.6 (offset 0.2 0.1)) (layers "*.Cu" "*.Mask") (net "N1"))
    (pad "3" thru_hole roundrect (at 8 0 135) (size 2.0 1.2) (drill 0.5 (offset 0.2 -0.1)) (layers "*.Cu" "*.Mask") (roundrect_rratio 0.25) (net "N1"))
    (pad "4" smd circle (at 12 0 90) (size 1.4 1.4) (layers "B.Cu" "B.Mask") (net "N1"))
    (pad "5" smd rect (at 16 0 120) (size 1.4 0.8) (layers "B.Cu" "B.Mask") (net "N1"))
    (pad "6" smd trapezoid (at 20 0 120) (size 2.0 1.0) (rect_delta 0.2 0.3) (layers "B.Cu" "B.Mask") (net "N1"))
  )
)
"""


class PadPolygonRules(unittest.TestCase):
    def test_arc_and_circle_segment_counts(self):
        self.assertEqual(ns._kicad_arc_segments(0, 5000), 16)
        self.assertEqual(ns._kicad_arc_segments(200_000, 5000), 16)
        self.assertEqual(ns._kicad_arc_segments(276_000, 5000), 16)
        self.assertEqual(ns._kicad_arc_segments(277_000, 5000), 17)
        self.assertEqual(ns._kicad_arc_segments(400_000, 5000), 20)
        self.assertEqual(ns._kicad_arc_segments(1_000_000, 5000), 31)
        self.assertEqual(ns._kicad_circle_segments(270_000, 5000), 16)
        self.assertEqual(ns._kicad_circle_segments(280_000, 5000), 24)
        self.assertEqual(ns._kicad_circle_segments(600_000, 5000), 24)
        self.assertEqual(ns._kicad_circle_segments(620_000, 5000), 32)

    def test_circle_and_oval_bounds_and_counts(self):
        c_out = ns._circle_polygon_nm(0, 0, 500_000, 5000, outside=True)
        self.assertEqual(len(c_out), 24)
        xs = [p[0] for p in c_out]
        ys = [p[1] for p in c_out]
        self.assertLessEqual(abs(max(xs) - 500_000), 2)
        self.assertLessEqual(abs(min(xs) + 500_000), 2)
        self.assertLessEqual(abs(max(ys) - 500_000), 2)
        self.assertLessEqual(abs(min(ys) + 500_000), 2)

        c_in = ns._circle_polygon_nm(0, 0, 500_000, 5000, outside=False)
        self.assertEqual(len(c_in), 24)
        for x, y in c_in:
            self.assertAlmostEqual(math.hypot(x, y), 500_000, delta=2.0)

        for w, h in ((2_000_000, 800_000), (800_000, 2_000_000)):
            ov = ns._oval_local_nm(w, h, 5000)
            self.assertEqual(len(ov), 24)
            self.assertAlmostEqual(max(p[0] for p in ov), w / 2.0, delta=2.0)
            self.assertAlmostEqual(min(p[0] for p in ov), -w / 2.0, delta=2.0)
            self.assertAlmostEqual(max(p[1] for p in ov), h / 2.0, delta=2.0)
            self.assertAlmostEqual(min(p[1] for p in ov), -h / 2.0, delta=2.0)
        self.assertEqual(ns._oval_local_nm(0, 1000, 5000), [])

    def test_roundrect_corners_and_chamfers(self):
        # r=200 um -> N=16 -> 3 interior + 2 clipped = 5 per corner = 20 total
        pts = ns._roundrect_local_nm(1_000_000, 800_000, 0.25, max_err_nm=5000)
        self.assertEqual(len(pts), 20)
        self.assertAlmostEqual(min(p[0] for p in pts), -500_000, delta=1.0)
        self.assertAlmostEqual(max(p[1] for p in pts), 400_000, delta=1.0)
        # r=300 um -> N=17 -> 4 interior + 2 clipped = 6 per corner = 24 total
        pts300 = ns._roundrect_local_nm(2_000_000, 1_200_000, 0.25, max_err_nm=5000)
        self.assertEqual(len(pts300), 24)
        # All four corners chamfered at 0.5 on 2x1 mm -> 6 unique vertices (hexagon)
        hex_pts = ns._roundrect_local_nm(
            2_000_000, 1_000_000, 0.5, 0.5,
            ("top_left", "top_right", "bottom_right", "bottom_left"), max_err_nm=5000,
        )
        self.assertEqual(len(hex_pts), 6)

    def test_annulus_and_convex_inflation_and_rules(self):
        ring = ns._annulus_polygon_nm(10_000_000, 10_000_000, 400_000, 200_000, 5000)
        self.assertGreater(len(ring), 20)
        self.assertFalse(ns._point_in_ring((10_000_000, 10_000_000), ring))
        self.assertTrue(ns._point_in_ring((10_000_000, 10_300_000), ring))
        solid = ns._annulus_polygon_nm(0, 0, 150_000, 0, 5000)
        self.assertTrue(ns._point_in_ring((0, 0), solid))

        sq = [(0, 0), (1_000_000, 0), (1_000_000, 1_000_000), (0, 1_000_000)]
        inf = ns._inflate_convex_polygon_nm(sq, 100_000, 5000)
        self.assertIsNotNone(inf)
        self.assertEqual(min(p[0] for p in inf), -100_000)
        self.assertEqual(max(p[1] for p in inf), 1_100_000)
        # Non-convex L-shape returns None so caller falls back cleanly
        l_shape = [(0, 0), (2_000_000, 0), (2_000_000, 1_000_000), (1_000_000, 1_000_000),
                   (1_000_000, 2_000_000), (0, 2_000_000)]
        self.assertIsNone(ns._inflate_convex_polygon_nm(l_shape, 100_000, 5000))
        self.assertIsNone(ns._inflate_convex_polygon_nm([(0, 0), (10, 0)], 100, 5000))

        # smd_smd clearance and max_error from .kicad_pro
        with tempfile.TemporaryDirectory() as tmp:
            pcb_p = os.path.join(tmp, "b.kicad_pcb")
            pro_p = os.path.join(tmp, "b.kicad_pro")
            with open(pcb_p, "w", encoding="utf-8") as f:
                f.write(ALL_SHAPES_BOARD)
            with open(pro_p, "w", encoding="utf-8") as f:
                json.dump({
                    "board": {"design_settings": {"rules": {"max_error": 0.01}}},
                    "net_settings": {"classes": [{"name": "Default", "clearance": 0.25, "track_width": 0.2,
                                                  "via_diameter": 0.6, "via_drill": 0.3}]},
                }, f)
            dsn = ns.export_dsn_text(ALL_SHAPES_BOARD, "b.dsn", board_path=pcb_p)
            self.assertIn("(clearance 62.5 (type smd_smd))", dsn)
            # Zero max_error falls back to 5000 nm
            with open(pro_p, "w", encoding="utf-8") as f:
                json.dump({"board": {"design_settings": {"rules": {"max_error": 0.0}}}}, f)
            dsn_default = ns.export_dsn_text(ALL_SHAPES_BOARD, "b.dsn", board_path=pcb_p)
            self.assertIn("(clearance 50 (type smd_smd))", dsn_default)


class DsnComparatorUnit(unittest.TestCase):
    BASE_A = """(pcb a.dsn
  (parser (string_quote ") (space_in_quoted_tokens on)
    (constant HR_PAD_V1_1 "(250 - (path hole 500 5000 -5000 5000 -5000))")
  )
  (resolution um 10) (unit um)
  (structure
    (keepout "kr_graphic|mask|U1|F.Mask" (polygon F.Cu 0  0 0  1000 0  1000 1000  0 1000  0 0) (rule (clearance 50) (clearance 120 (type via_via))))
    (keepout "" (polygon F.Cu 0  0 0  5000 0  5000 5000  0 5000  0 0) (window (polygon F.Cu 0  1000 1000  2000 1000  2000 2000  1000 2000  1000 1000)))
    (layer F.Cu (type signal) (property (index 0)))
    (layer B.Cu (type signal) (property (index 1)))
    (boundary (path pcb 0  0 0  20000 0  20000 -20000  0 -20000  0 0))
    (via Via0)
    (rule (width 200) (clearance 200) (clearance 50 (type smd_smd)))
  )
  (placement
    (component ImgA
      (place U1 10000 -10000 back 90)
    )
  )
  (library
    (image ImgA
      (pin PsRect (rotate 0) 1 1000 0)
      (pin PsOval 2 2000 0)
      (pin PsCirc __nonum_0 3000 0)
      (keepout "" (circle F.Cu 800 4000 0))
    )
    (padstack PsRect (shape (rect F.Cu -500 -250 500 250)) (attach off))
    (padstack PsOval (shape (path F.Cu 400  -300 0  300 0)) (attach off))
    (padstack PsCirc (shape (circle F.Cu 600 50 0)) (attach off))
    (padstack Via0 (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off))
  )
  (network
    (net N1 (pins U1-1 U1-2))
    (class kicad_default N1 (circuit (use_via Via0)) (rule (width 200) (clearance 200)))
  )
  (wiring)
)
"""

    # Geometrically identical to BASE_A, but placed front 0 with renamed padstacks and polygon rect
    EQUIV_B = """(pcb b.dsn
  (parser (string_quote ") (space_in_quoted_tokens on)
    (constant HR_PAD_V1_9 "(250 - (path hole 500 5000 -5000 5000 -5000))")
  )
  (resolution um 10) (unit um)
  (structure
    (keepout "kr_graphic|mask|U1|F.Mask" (polygon F.Cu 0  0 0  1000 0  1000 1000  0 1000  0 0) (rule (clearance 50) (clearance 120 (type via_via))))
    (keepout "" (polygon F.Cu 0  0 0  5000 0  5000 5000  0 5000  0 0) (window (polygon F.Cu 0  1000 1000  2000 1000  2000 2000  1000 2000  1000 1000)))
    (layer F.Cu (type signal) (property (index 0)))
    (layer B.Cu (type signal) (property (index 1)))
    (boundary (path pcb 0  0 0  20000 0  20000 -20000  0 -20000  0 0))
    (via ViaAlt)
    (rule (width 200) (clearance 200) (clearance 50 (type smd_smd)))
  )
  (placement
    (component ImgB
      (place U1 10000 -10000 front 0)
    )
  )
  (library
    (image ImgB
      (pin Pad_1 1 0 -1000)
      (pin Pad_2 2 0 -2000)
      (pin Pad_3 noname_a 0 -3000)
      (keepout "" (circle B.Cu 800 0 -4000))
    )
    (padstack Pad_1 (shape (polygon B.Cu 0  -250 -500  250 -500  250 500  -250 500  -250 -500)) (attach off))
    (padstack Pad_2 (shape (path B.Cu 400  0 300  0 -300)) (attach off))
    (padstack Pad_3 (shape (circle B.Cu 600 0 -50)) (attach off))
    (padstack ViaAlt (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off))
  )
  (network
    (net N1 (pins U1-1 U1-2))
    (class kicad_default N1 (circuit (use_via ViaAlt)) (rule (width 200) (clearance 200)))
  )
  (wiring)
)
"""

    def test_equivalent_geometry_matches_across_representation(self):
        rep = dc.compare_dsn_texts(self.BASE_A, self.EQUIV_B)
        self.assertTrue(rep["equal"], rep)
        self.assertEqual(rep["pins_a"], 3)
        self.assertEqual(rep["max_pad_edge_um"], 0.0)
        self.assertEqual(rep["keepouts_a"], 3)
        self.assertEqual(rep["max_keepout_diff_um"], 0.0)

    def test_detects_each_difference_kind_and_cli(self):
        cases = [
            ("structure_rule", self.EQUIV_B.replace("(clearance 50 (type smd_smd))", "")),
            ("layers", self.EQUIV_B.replace("B.Cu", "Bot.Cu")),
            ("net_rules", self.EQUIV_B.replace("(rule (width 200) (clearance 200))", "(rule (width 250) (clearance 200))")),
            ("constants", self.EQUIV_B.replace('(constant HR_PAD_V1_9 "(250 - (path hole 500 5000 -5000 5000 -5000))")', "")),
            ("pad_shapes", self.EQUIV_B.replace("250 500", "260 500")),
            ("pins", self.EQUIV_B.replace("(pin Pad_3 noname_a 0 -3000)", "")),
            ("net_pins", self.EQUIV_B.replace("(pins U1-1 U1-2)", "(pins U1-1)")),
            ("keepouts", self.EQUIV_B.replace("(circle B.Cu 800 0 -4000)", "(circle B.Cu 850 0 -4000)")),
            ("keepouts", self.EQUIV_B.replace("(clearance 50)", "(clearance 80)")),
            ("keepouts", self.EQUIV_B.replace("(window (polygon F.Cu 0  1000 1000  2000 1000  2000 2000  1000 2000  1000 1000))", "")),
        ]
        for section, mutated in cases:
            with self.subTest(section=section):
                rep = dc.compare_dsn_texts(self.BASE_A, mutated)
                self.assertFalse(rep["equal"])
                self.assertIn(section, [d["section"] for d in rep["diffs"]])

        # Multi-shape custom pad union bbox diff
        custom_b = self.EQUIV_B.replace(
            "(padstack Pad_1 (shape (polygon B.Cu 0  -250 -500  250 -500  250 500  -250 500  -250 -500)) (attach off))",
            "(padstack Pad_1 (shape (rect B.Cu -250 -500 250 500)) (shape (circle B.Cu 200 300 0)) (attach off))",
        )
        rep_c = dc.compare_dsn_texts(self.BASE_A, custom_b)
        self.assertFalse(rep_c["equal"])
        self.assertEqual(rep_c["custom_union_pads"], 1)

        # Keepout count mismatch
        extra_ko = self.EQUIV_B.replace(
            '(keepout "" (circle B.Cu 800 0 -4000))',
            '(keepout "" (circle B.Cu 800 0 -4000)) (keepout "" (circle B.Cu 800 1000 -4000))',
        )
        rep_k = dc.compare_dsn_texts(self.BASE_A, extra_ko)
        self.assertFalse(rep_k["equal"])
        self.assertEqual(rep_k["diffs"][0]["items"][0]["reason"], "polygon_count_diff")

        # CLI exit codes and JSON output
        with tempfile.TemporaryDirectory() as tmp:
            pa, pb, pc = (os.path.join(tmp, n) for n in ("a.dsn", "b.dsn", "c.dsn"))
            for path, content in ((pa, self.BASE_A), (pb, self.EQUIV_B), (pc, extra_ko)):
                with open(path, "w", encoding="utf-8") as f:
                    f.write(content)
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(dc.main([pa, pb]), 0)
            self.assertIn("EQUAL", buf.getvalue())
            buf2 = io.StringIO()
            with contextlib.redirect_stdout(buf2):
                self.assertEqual(dc.main([pa, pc, "--json"]), 1)
            self.assertFalse(json.loads(buf2.getvalue())["equal"])


@unittest.skipUnless(_have_kicad() or os.environ.get("KR_REQUIRE_LIVE") == "1", "KiCad not available")
class LiveDsnParity(unittest.TestCase):
    """Compare pcbnew DSN and SWIG-free DSN geometrically on all pad shapes and on glasgow_revC."""

    def _prepare_both(self, pcb_path, tmp):
        out = json.loads(
            kr.run_hidden(
                [sys.executable, os.path.join(TOOLS, "kicad_roundtrip.py"), "prepare", pcb_path, os.path.join(tmp, "sw")],
                env=dict(os.environ, KR_NO_SWIG="0"),
                capture_output=True,
                text=True,
                check=True,
            ).stdout.strip().splitlines()[-1]
        )
        _, dsn_ns = kr.prepare(pcb_path, os.path.join(tmp, "ns"), reader=kr.BoardReader(True))
        with open(out["dsn"], encoding="utf-8") as fa, open(dsn_ns, encoding="utf-8") as fb:
            return fa.read(), fb.read()

    def test_all_pad_shapes_match_pcbnew_geometrically(self):
        for max_err in (0.005, 0.01):
            with self.subTest(max_error=max_err), tempfile.TemporaryDirectory() as tmp:
                pcb_path = os.path.join(tmp, "shapes.kicad_pcb")
                pro_path = os.path.join(tmp, "shapes.kicad_pro")
                with open(pcb_path, "w", encoding="utf-8", newline="\n") as f:
                    f.write(ALL_SHAPES_BOARD)
                with open(pro_path, "w", encoding="utf-8") as f:
                    json.dump({
                        "board": {
                            "design_settings": {
                                "rules": {"max_error": max_err},
                                "defaults": {"tent_vias_front": True, "tent_vias_back": True},
                            }
                        }
                    }, f)
                ta, tb = self._prepare_both(pcb_path, tmp)
                rep = dc.compare_dsn_texts(ta, tb, pad_tol_um=0.05, keepout_tol_um=6.0)
                self.assertTrue(rep["equal"], rep)
                self.assertEqual(rep["pins_a"], 21)
                self.assertLess(rep["max_pad_edge_um"], 0.02)

    def test_glasgow_revC_matches_pcbnew_geometrically(self):
        board = os.path.join(ROOT, "bench", "corpus", "krt", "glasgow_revC.kicad_pcb")
        with tempfile.TemporaryDirectory() as tmp:
            ta, tb = self._prepare_both(board, tmp)
            rep = dc.compare_dsn_texts(ta, tb, pad_tol_um=0.05, keepout_tol_um=6.0)
        self.assertTrue(rep["equal"], rep)
        self.assertEqual(rep["keepouts_a"], 55)
        self.assertEqual(rep["keepouts_b"], 55)
        self.assertLess(rep["max_pad_edge_um"], 0.02)


if __name__ == "__main__":
    unittest.main()
