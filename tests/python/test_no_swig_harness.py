#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and live KiCad 10 integration tests for the SWIG-free harness (Plan item 18 / Step P4).

Exercises `tools/kicad_noswig.py` and the `--no-swig` / `KR_NO_SWIG=1` / auto-fallback paths
in `tools/kicad_roundtrip.py`, `tools/incremental_check.py`, `tools/bench.py`, and
`tools/rule_corpus.py`, verifying zero `import pcbnew` usage.
"""
import ast
import contextlib
import io
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import bench  # noqa: E402
import compare_routes  # noqa: E402
import connectivity_score  # noqa: E402
import gap_report  # noqa: E402
import incremental_check as ic  # noqa: E402
import kicad_noswig as ns  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import rule_corpus as rc  # noqa: E402


KICAD9_BOARD = """(kicad_pcb (version 20241229) (generator "pcbnew")
\t# Sample KiCad 9 board with aliases, shapes, graphics, zones, tracks, vias
\t(layers
\t\t(0 "F.Cu" signal "top_cu")
\t\t(1 "In1.Cu" power "gnd_plane")
\t\t(31 "B.Cu" signal "bot_cu")
\t\t(38 "F.Mask" user)
\t\t(39 "B.Mask" user)
\t\t(44 "Edge.Cuts" user)
\t)
\t(setup
\t\t(pad_to_mask_clearance 0.05)
\t\t(solder_mask_min_width 0.1)
\t\t(solder_mask_to_copper_clearance 0.15)
\t\t(tent_vias_front no)
\t\t(tent_vias_back yes)
\t)
\t(net 0 "")
\t(net 1 "GND")
\t(net 2 "SIG_A")
\t(net 3 "SIG_B")
\t(net 4 "OFF_NET")
\t(gr_line (start 0 0) (end 40 0) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
\t(gr_line (start 40 0) (end 40 20) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
\t(gr_arc (start 40 20) (mid 20 22) (end 0 20) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
\t(gr_line (start 0 20) (end 0 0) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
\t(gr_rect (start 18 8) (end 22 12) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))
\t(gr_text "HELLO\\nWORLD" (at 10 15 0) (layer "F.Cu") (effects (font (size 1 1) (thickness 0.15)) (justify left top)))
\t(gr_text "REV" (at 12 16 90) (layer "B.Cu") (effects (font (size 1 1) (thickness 0.15)) (justify right bottom mirror)))
\t(gr_text_box "BOX" (start 2 15) (end 5 18) (layer "F.Cu"))
\t(gr_line (start 2 2) (end 4 2) (stroke (width 0.2) (type solid)) (layer "F.Cu"))
\t(gr_arc (start 5 2) (mid 6 3) (end 7 2) (stroke (width 0.2) (type solid)) (layer "F.Cu"))
\t(gr_circle (center 8 3) (end 8.5 3) (stroke (width 0.2) (type solid)) (fill no) (layer "F.Cu"))
\t(gr_circle (center 10 3) (end 10.5 3) (stroke (width 0.1) (type solid)) (fill solid) (layer "F.Cu"))
\t(gr_rect (start 12 2) (end 13 3) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Cu"))
\t(gr_rect (start 14 2) (end 15 3) (stroke (width 0.1) (type solid)) (fill yes) (layer "F.Cu"))
\t(gr_poly (pts (xy 26 2) (xy 28 2) (xy 27 4)) (stroke (width 0.1) (type solid)) (fill yes) (layer "F.Mask"))
\t(gr_poly (pts (xy 4.5 9.5) (xy 5.5 9.5) (xy 5.5 10.5) (xy 4.5 10.5)) (stroke (width 0) (type solid)) (fill yes) (layer "F.Mask"))
\t(gr_text "HIDDEN" (at 10 10 0) (layer "F.Cu") (hide yes) (effects (font (size 1 1) (thickness 0.15))))
\t(footprint "Lib:R_Test" (layer "F.Cu") (at 5 10 0)
\t\t(property "Reference" "R1" (at 0 -2 0) (layer "F.SilkS"))
\t\t(property "Value" "10k" (at 0 2 0) (layer "F.Fab"))
\t\t(fp_line (start -1 -1) (end 1 -1) (stroke (width 0.15) (type solid)) (layer "F.Cu"))
\t\t(pad "1" thru_hole circle (at 0 0 0) (size 1.6 1.6) (drill 0.8 (offset 0.1 0)) (layers "*.Cu" "*.Mask") (net 1 "GND") (clearance 0.45) (uuid "11111111-1111-4111-8111-111111111111"))
\t\t(pad "1" thru_hole oval (at 2 0 90) (size 2.0 1.2) (drill oval 1.0 0.6) (layers "*.Cu" "*.Mask") (net 2 "SIG_A") (clearance 0.4) (uuid "11111111-1111-4111-8111-111111111112"))
\t\t(pad "2" smd roundrect (at 4 0 45) (size 1.2 0.8) (layers "F.Cu" "F.Mask") (roundrect_rratio 0.25) (chamfer_ratio 0.2) (chamfer top_left bottom_right) (net 3 "SIG_B") (uuid "11111111-1111-4111-8111-111111111113"))
\t\t(pad "3" smd trapezoid (at 6 0 0) (size 1.0 0.8) (rect_delta 0.1 0.0) (layers "F.Cu" "F.Mask") (net 2 "SIG_A") (uuid "11111111-1111-4111-8111-111111111114"))
\t\t(pad "4" smd custom (at 8 0 0) (size 0.5 0.5) (layers "F.Cu" "F.Mask") (net 3 "SIG_B")
\t\t\t(options (clearance outline) (anchor rect))
\t\t\t(primitives
\t\t\t\t(gr_poly (pts (xy -0.4 -0.4) (xy 0.4 -0.4) (xy 0.4 0.4) (xy -0.4 0.4)))
\t\t\t\t(gr_line (start -0.5 0) (end 0.5 0) (width 0.2))
\t\t\t\t(gr_circle (center 0 0.3) (end 0.2 0.3) (width 0.1))
\t\t\t\t(gr_rect (start -0.2 -0.2) (end 0.2 0.2) (width 0.1))
\t\t\t)
\t\t\t(uuid "11111111-1111-4111-8111-111111111115"))
\t\t(pad "" np_thru_hole circle (at 0 3) (size 1.0 1.0) (drill 1.0) (layers "*.Mask"))
\t)
\t(footprint "Lib:U_Back" (layer "B.Cu") (at 30 10 90)
\t\t(attr smd allow_soldermask_bridges)
\t\t(fp_text reference "U-1" (at 0 0 0) (layer "B.SilkS"))
\t\t(fp_text value "IC" (at 0 1 0) (layer "B.Fab"))
\t\t(fp_poly (pts (xy -1 -1) (xy 1 -1) (xy 1 1) (xy -1 1)) (stroke (width 0) (type solid)) (fill yes) (layer "B.Mask"))
\t\t(pad "1" smd rect (at 0 0 90) (size 1.0 0.6) (layers "B.Cu" "B.Mask") (net 1 "GND") (uuid "22222222-2222-4222-8222-222222222221"))
\t\t(pad "2" thru_hole rect (at 0 2 0) (size 1.2 1.2) (drill 0.6) (layers "F&B.Cu" "*.Mask") (net 2 "SIG_A") (uuid "22222222-2222-4222-8222-222222222222"))
\t\t(pad "3" smd rect (at 0 4 45) (size 1.0 0.6) (layers "B.Cu" "B.Mask") (net 3 "SIG_B") (uuid "22222222-2222-4222-8222-222222222223"))
\t)
\t(footprint "Lib:Off" (layer "F.Cu") (at 50 10)
\t\t(property "Reference" "J_OFF" (at 0 0 0) (layer "F.SilkS"))
\t\t(pad "1" smd rect (at 0 0 0) (size 1.0 1.0) (layers "F.Cu") (net 4 "OFF_NET") (uuid "33333333-3333-4333-8333-333333333331"))
\t\t(pad "2" smd rect (at -30 0 0) (size 1.0 1.0) (layers "F.Cu") (net 4 "OFF_NET") (uuid "33333333-3333-4333-8333-333333333332"))
\t)
\t(segment (start 5 10) (end 11 10) (width 0.3) (layer "F.Cu") (net 2) (uuid "44444444-4444-4444-8444-444444444441"))
\t(arc (start 11 10) (mid 15 11) (end 19 10) (width 0.3) (layer "F.Cu") (net 2) (uuid "44444444-4444-4444-8444-444444444442"))
\t(segment (start 1 1) (end 2 1) (width 0.25) (layer "F.Cu") (net 2) (locked yes) (uuid "44444444-4444-4444-8444-444444444443"))
\t(via (at 19 10) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2) (uuid "55555555-5555-4555-8555-555555555551"))
\t(zone (net 1) (net_name "GND") (layer "B.Cu") (uuid "66666666-6666-4666-8666-666666666661")
\t\t(polygon (pts (xy 1 1) (xy 39 1) (xy 39 19) (xy 1 19)))
\t\t(filled_polygon (layer "B.Cu") (pts (xy 1 1) (xy 39 1) (xy 39 19) (xy 1 19)))
\t)
\t(zone (net 0) (net_name "") (layers "F.Cu") (uuid "66666666-6666-4666-8666-666666666662")
\t\t(keepout (tracks not_allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))
\t\t(polygon (pts (xy 32 2) (xy 35 2) (xy 35 5) (xy 32 5)))
\t)
\t(zone (net 0) (net_name "") (layers "F.Cu") (uuid "66666666-6666-4666-8666-666666666663")
\t\t(keepout (tracks allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))
\t\t(polygon (pts (xy 32 14) (xy 35 14) (xy 35 17) (xy 32 17)))
\t)
\t(zone (net 0) (net_name "") (layers "F.Cu") (uuid "66666666-6666-4666-8666-666666666664")
\t\t(keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints not_allowed))
\t\t(polygon (pts (xy 36 14) (xy 38 14) (xy 38 17) (xy 36 17)))
\t)
\t(zone (net 0) (net_name "") (layers "F.Cu") (name "kr_tmp_keepout:66666666-6666-4666-8666-666666666665") (uuid "66666666-6666-4666-8666-666666666665")
\t\t(keepout (tracks not_allowed) (vias not_allowed))
\t\t(polygon (pts (xy 2 2) (xy 3 2) (xy 3 3) (xy 2 3)))
\t)
)
"""

KICAD10_BOARD = """(kicad_pcb (version 20260206) (generator "pcbnew")
\t(layers
\t\t(0 "F.Cu" signal)
\t\t(2 "B.Cu" signal)
\t\t(44 "Edge.Cuts" user)
\t)
\t(gr_rect (start 0 0) (end 20 10) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))
\t(footprint "Lib:R" (layer "F.Cu") (at 5 5)
\t\t(property "Reference" "R1" (at 0 0 0) (layer "F.SilkS"))
\t\t(pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu") (net "VCC") (uuid "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa1"))
\t\t(pad "2" thru_hole circle (at 5 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu") (net "NET_1") (uuid "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa2"))
\t)
\t(footprint "Lib:R" (layer "F.Cu") (at 15 5 0)
\t\t(property "Reference" "R2" (at 0 0 0) (layer "F.SilkS"))
\t\t(pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu") (net "VCC") (uuid "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa3"))
\t\t(pad "2" thru_hole circle (at 0 2) (size 1.2 1.2) (drill 0.6) (layers "*.Cu") (net "NET_1") (uuid "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa4"))
\t)
)
"""

PROJECT_JSON = {
    "board": {
        "design_settings": {
            "rules": {
                "min_clearance": 0.2,
                "min_copper_edge_clearance": 0.3,
                "solder_mask_to_copper_clearance": 0.15,
                "solder_mask_min_width": 0.1,
                "solder_mask_clearance": 0.05,
            },
            "defaults": {
                "tent_vias_front": False,
                "tent_vias_back": True,
            },
        }
    },
    "net_settings": {
        "classes": [
            {"name": "Default", "track_width": 0.25, "clearance": 0.2, "via_diameter": 0.8, "via_drill": 0.4},
            {"name": "POWER", "track_width": 0.8, "clearance": 0.25, "via_diameter": 1.0, "via_drill": 0.5, "priority": 1},
            {"name": "HV", "track_width": 0.3, "clearance": 1.5, "via_diameter": 0.9, "via_drill": 0.4, "priority": 0},
        ],
        "netclass_assignments": {
            "GND": ["POWER"],
            "SIG_A": "HV",
        },
        "netclass_patterns": [
            {"netclass": "POWER", "pattern": "SIG_A"},
            {"netclass": "POWER", "pattern": "VCC"},
        ],
    },
}


class NoSwigParserAndGeometry(unittest.TestCase):
    def test_sexpr_parser_and_errors(self):
        roots = ns.parse_sexpr('# header comment\n(a "hello \\"world\\"\\n\\r\\t\\\\" (b 1 2) # inline\n)')
        self.assertEqual(len(roots), 1)
        r = roots[0]
        self.assertEqual(r.head, "a")
        self.assertEqual(r.atom(1), 'hello "world"\n\r\t\\')
        self.assertEqual(r.find("b").num(1), 1.0)
        self.assertEqual(r.find("b").num(99, 7.5), 7.5)
        self.assertEqual(r.find("missing"), None)
        self.assertEqual(ns.parse_sexpr("(x nonnum)")[0].num(1, 3.0), 3.0)
        for bad in ("(a b", "a)", '(a "unterm', '(a "bad\\'):
            with self.assertRaises(ValueError):
                ns.parse_sexpr(bad)

    def test_rotate_and_shapes(self):
        self.assertEqual(ns.kicad_rotate(3.0, 4.0, 0.0), (3.0, 4.0))
        self.assertEqual(ns.kicad_rotate(3.0, 4.0, 90.0), (4.0, -3.0))
        self.assertEqual(ns.kicad_rotate(3.0, 4.0, 180.0), (-3.0, -4.0))
        self.assertEqual(ns.kicad_rotate(3.0, 4.0, 270.0), (-4.0, 3.0))
        rx, ry = ns.kicad_rotate(1.0, 0.0, 45.0)
        self.assertAlmostEqual(rx, 0.70710678, places=6)
        self.assertAlmostEqual(ry, -0.70710678, places=6)
        self.assertEqual(ns._circle_polygon_nm(0, 0, 0), [])
        self.assertEqual(ns._capsule_polygon_nm((0, 0), (10, 0), 0), [])
        self.assertGreaterEqual(len(ns._capsule_polygon_nm((0, 0), (0, 0), 5000)), 12)
        # Collinear arc falls back to straight segment
        self.assertEqual(ns._arc_points_nm((0, 0), (5, 0), (10, 0)), [(0, 0), (10, 0)])
        # Both CW and CCW arcs
        self.assertGreater(len(ns._arc_points_nm((0, 0), (50000, -50000), (100000, 0))), 2)
        self.assertGreater(len(ns._arc_points_nm((0, 0), (50000, 50000), (100000, 0))), 2)
        # Oval vertical, horizontal, square
        self.assertGreater(len(ns._oval_local_nm(2000, 1000)), 8)
        self.assertGreater(len(ns._oval_local_nm(1000, 2000)), 8)
        self.assertGreater(len(ns._oval_local_nm(1000, 1000)), 8)
        # Roundrect plain & chamfered
        self.assertEqual(len(ns._roundrect_local_nm(1000, 1000, 0.0)), 4)
        self.assertGreater(len(ns._roundrect_local_nm(1000, 1000, 0.25, 0.2, ("top_left", "top_right", "bottom_right", "bottom_left"))), 4)

    def test_expand_layers_and_poly_distance(self):
        cu = ["F.Cu", "In1.Cu", "B.Cu"]
        self.assertEqual(ns._expand_layers(["*.Cu", "F&B.Cu", "*.Mask", "In*.Cu", "Edge.Cuts"], cu),
                         ["F.Cu", "In1.Cu", "B.Cu", "F.Mask", "B.Mask", "Edge.Cuts"])
        a = [(0, 0), (100, 0), (100, 100), (0, 100)]
        b = [(200, 0), (300, 0), (300, 100), (200, 100)]
        c = [(50, 50), (150, 50), (150, 150), (50, 150)]
        self.assertAlmostEqual(ns._poly_poly_dist_nm(a, b), 100.0)
        self.assertEqual(ns._poly_poly_dist_nm(a, c), 0.0)
        self.assertEqual(ns._poly_poly_dist_nm([], a), float("inf"))


class NoSwigBoardPipeline(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.pcb9 = os.path.join(self.tmp.name, "sample9.kicad_pcb")
        self.pro9 = os.path.join(self.tmp.name, "sample9.kicad_pro")
        with open(self.pcb9, "w", encoding="utf-8") as f:
            f.write(KICAD9_BOARD)
        with open(self.pro9, "w", encoding="utf-8") as f:
            json.dump(PROJECT_JSON, f)
        self.pcb10 = os.path.join(self.tmp.name, "sample10.kicad_pcb")
        with open(self.pcb10, "w", encoding="utf-8") as f:
            f.write(KICAD10_BOARD)
        with open(os.path.join(self.tmp.name, "sample10.kicad_pro"), "w", encoding="utf-8") as f:
            json.dump(PROJECT_JSON, f)

    def tearDown(self):
        kr.set_no_swig(None)
        self.tmp.cleanup()

    def test_refuses_kicad1099_and_future_board_versions(self):
        nightly = KICAD10_BOARD.replace("(version 20260206)", "(version 20261031)")
        with self.assertRaises(ValueError) as ctx:
            ns.parse_board(nightly)
        msg = str(ctx.exception)
        self.assertIn("20261031", msg)
        self.assertIn("KiCad 10.99 nightly", msg)
        self.assertIn("11.0.0-rc1", msg)
        self.assertIn("20260206", msg)
        self.assertIn("kicad-cli pcb downgrade", msg)

        future = KICAD10_BOARD.replace("(version 20260206)", "(version 20270101)")
        with self.assertRaises(ValueError) as ctx2:
            ns.parse_board(future)
        msg2 = str(ctx2.exception)
        self.assertIn("20270101", msg2)
        self.assertIn("20260206", msg2)
        self.assertIn("kicad-cli pcb downgrade", msg2)

        bad_ver = KICAD10_BOARD.replace("(version 20260206)", '(version "20260206")')
        with self.assertRaises(ValueError) as ctx3:
            ns.parse_board(bad_ver)
        self.assertIn("invalid board version", str(ctx3.exception))

        duplicate = KICAD10_BOARD.replace("(version 20260206)", "(version 20260206) (version 20261031)")
        with self.assertRaisesRegex(ValueError, "duplicate board version"):
            ns.parse_board(duplicate)

        no_ver = KICAD10_BOARD.replace("(version 20260206)", "")
        self.assertEqual(ns.parse_board(no_ver)["version"], 20240101)

    def test_duplicate_references_keep_distinct_placements_and_net_pins(self):
        # watchy repeats references on test points. A real suffix must take priority.
        text = KICAD10_BOARD.replace('"Reference" "R2"', '"Reference" "R1"')
        text = text.rstrip()[:-1] + """(footprint "Lib:X" (layer "F.Cu") (at 4 4)
            (property "Reference" "R1@1")))"""
        dsn = ns.export_dsn_text(text, "repeated.dsn")
        self.assertIn("(place R1 5000 -5000", dsn)
        self.assertIn("(place R1@2 15000 -5000", dsn)
        self.assertIn("(place R1@1 4000 -4000", dsn)
        self.assertIn("(pins R1-1 R1@2-1)", dsn)
        self.assertIn("(pins R1-2 R1@2-2)", dsn)

    def test_declared_inner_ids_set_dsn_and_blind_via_order(self):
        # The swapped names in the item 168 cross-format fixture must remain swapped.
        text = KICAD10_BOARD.replace('(2 "B.Cu" signal)',
                                     '(6 "In1.Cu" signal) (4 "In2.Cu" signal) (2 "B.Cu" signal)')
        dsn = ns.export_dsn_text(text, "swap.dsn")
        structure = ns.sc._child(ns.sc.tree(dsn)[0], "structure")
        self.assertEqual([x[1] for x in structure[1:] if isinstance(x, list) and x[0] == "layer"],
                         ["F.Cu", "In2.Cu", "In1.Cu", "B.Cu"])
        ses = """(session swap.ses (base_design swap.dsn) (routes (resolution um 10)
          (library_out (padstack "Via[1-2]_600:300_um"
            (shape (circle In1.Cu 600)) (shape (circle In2.Cu 600))))
          (network_out (net VCC (via "Via[1-2]_600:300_um" 10000 -10000)))))"""
        imported = ns.parse_board(ns.import_ses_text(text, ses))
        self.assertEqual(imported["vias"][0]["layers"], ["In2.Cu", "In1.Cu"])

    def test_live_swig_editor_refuses_before_import_or_file_changes(self):
        with mock.patch.dict(os.environ, {"KR_NO_SWIG": "1"}), \
                mock.patch.dict(sys.modules, {"pcbnew": None}), \
                mock.patch.object(kr, "_pcbnew", side_effect=AssertionError("unexpected import")):
            work = os.path.join(self.tmp.name, "live")
            with self.assertRaisesRegex(RuntimeError, "route_live.*pcbnew"):
                kr.route_live(object(), self.pcb10, "router", work)
            self.assertFalse(os.path.exists(work))

    def test_signal_user_layer_is_not_copper(self):
        # The multichannel mixer demo labels User.1 through User.9 as signal.
        text = KICAD10_BOARD.replace('(2 "B.Cu" signal)',
                                     '(2 "B.Cu" signal) (39 "User.1" signal "Notes.Cu")')
        board = ns.parse_board(text)
        self.assertEqual(board["copper_canonical"], ["F.Cu", "B.Cu"])
        self.assertEqual(board["all_layer_aliases"]["User.1"], "Notes.Cu")
        dsn = ns.export_dsn_text(text, "demo.dsn")
        self.assertNotIn("Notes.Cu", dsn)
        self.assertIn("(layer F.Cu", dsn)
        self.assertIn("(layer B.Cu", dsn)

    def test_exported_copper_name_takes_priority_over_a_canonical_name(self):
        # KiCad writes the display name in the DSN. The inner layer uses the
        # old name of the back layer. Both display names are unique.
        text = KICAD10_BOARD.replace('(2 "B.Cu" signal)',
                                     '(4 "In1.Cu" signal "B.Cu") (6 "In2.Cu" power "Ground") '
                                     '(2 "B.Cu" signal "Lower") (39 "User.1" signal "Notes.Cu")')
        board = ns.parse_board(text)
        self.assertEqual(board["copper_canonical"], ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"])
        self.assertEqual(board["canonical_to_dsn"]["In1.Cu"], "B.Cu")
        self.assertEqual(board["dsn_to_canonical"]["B.Cu"], "In1.Cu")
        self.assertEqual(board["dsn_to_canonical"]["Lower"], "B.Cu")
        self.assertEqual(board["dsn_to_canonical"]["In2.Cu"], "In2.Cu")
        self.assertNotIn("Notes.Cu", board["dsn_to_canonical"])

    def test_colliding_aliases_keep_dsn_indices_and_ses_layers_across_orderings(self):
        # Test KiCad 10 standard, KiCad 10 reordered inner, and KiCad 8 legacy IDs.
        cases = [
            (
                "kicad10_standard",
                '(0 "F.Cu" signal "Upper Plane") (4 "In1.Cu" signal "B.Cu") '
                '(6 "In2.Cu" signal "In1.Cu") (2 "B.Cu" signal "F.Cu")',
                "20260206",
            ),
            (
                "kicad10_reordered_inner",
                '(0 "F.Cu" signal "Upper Plane") (6 "In2.Cu" signal "In1.Cu") '
                '(4 "In1.Cu" signal "B.Cu") (2 "B.Cu" signal "F.Cu")',
                "20260206",
            ),
            (
                "kicad8_legacy_ids",
                '(0 "F.Cu" signal "Upper Plane") (1 "In1.Cu" signal "B.Cu") '
                '(2 "In2.Cu" signal "In1.Cu") (31 "B.Cu" signal "F.Cu")',
                "20240108",
            ),
        ]
        ses_text = (
            '(session "demo.ses"\n'
            '  (base_design "demo.dsn")\n'
            '  (routes\n'
            '    (resolution um 10)\n'
            '    (library_out\n'
            '      (padstack "Via[0-1]_600:300_um"\n'
            '        (shape (circle "Upper Plane" 600))\n'
            '        (shape (circle B.Cu 600))\n'
            '      )\n'
            '    )\n'
            '    (network_out\n'
            '      (net SIG_A\n'
            '        (wire (path "Upper Plane" 2000 10000 -10000 20000 -10000))\n'
            '        (wire (path B.Cu 2000 20000 -10000 30000 -10000))\n'
            '        (wire (path In1.Cu 2000 30000 -10000 40000 -10000))\n'
            '        (wire (path F.Cu 2000 40000 -10000 50000 -10000))\n'
            '        (via "Via[0-1]_600:300_um" 20000 -10000)\n'
            '      )\n'
            '    )\n'
            '  )\n'
            ')\n'
        )
        for name, layers_expr, ver in cases:
            with self.subTest(case=name):
                text = KICAD10_BOARD.replace('(version 20260206)', f'(version {ver})')
                text = text.replace(
                    '(0 "F.Cu" signal)\n\t\t(2 "B.Cu" signal)',
                    layers_expr,
                )
                board = ns.parse_board(text)
                self.assertEqual(board["copper_canonical"], ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"])
                dsn = ns.export_dsn_text(text, "demo.dsn")
                # Check DSN layer order and (property (index N)) values.
                struct = ns.sc._child(ns.sc.tree(dsn)[0], "structure")
                dsn_layers = []
                for lnode in struct[1:]:
                    if isinstance(lnode, list) and lnode and lnode[0] == "layer":
                        prop = ns.sc._child(lnode, "property")
                        idx_node = ns.sc._child(prop, "index") if prop else None
                        idx = int(idx_node[1]) if idx_node and len(idx_node) > 1 else -1
                        dsn_layers.append((lnode[1], idx))
                self.assertEqual(
                    dsn_layers,
                    [("Upper Plane", 0), ("B.Cu", 1), ("In1.Cu", 2), ("F.Cu", 3)],
                )
                imported = ns.import_ses_text(text, ses_text)
                reloaded = ns.parse_board(imported)
                seg_layers = [t["layer"] for t in reloaded["tracks"]]
                self.assertEqual(seg_layers, ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"])
                self.assertEqual(len(reloaded["vias"]), 1)
                self.assertIn("(via blind ", imported)
                self.assertEqual(reloaded["vias"][0]["layers"], ["F.Cu", "In1.Cu"])

    def test_strip_prepare_and_export_dsn_kicad9(self):
        kr.set_no_swig(True)
        out = os.path.join(self.tmp.name, "prep")
        stripped, dsn, pours = kr.prepare(self.pcb9, out, keep_pours=True)
        self.assertEqual(pours, ["GND"])
        with open(stripped, encoding="utf-8") as f:
            st_text = f.read()
        self.assertNotIn("(segment ", st_text)
        self.assertNotIn("(arc ", st_text)
        self.assertNotIn("(via ", st_text)
        self.assertNotIn("kr_tmp_keepout:", st_text)
        self.assertIn("66666666-6666-4666-8666-666666666661", st_text)  # kept GND pour
        self.assertNotIn("66666666-6666-4666-8666-666666666664", st_text)  # placement-only rule area dropped

        with open(dsn, encoding="utf-8") as f:
            dsn_text = f.read()
        self.assertIn("HR_PAD_V1_11111111-1111-4111-8111-111111111111", dsn_text)
        self.assertIn("(layer top_cu", dsn_text)
        self.assertIn("(layer gnd_plane", dsn_text)
        self.assertIn("(layer bot_cu", dsn_text)
        self.assertIn("(wire_keepout ", dsn_text)
        self.assertIn("(via_keepout ", dsn_text)
        self.assertIn("(plane GND ", dsn_text)
        self.assertIn("kr_graphic|copper|board|top_cu", dsn_text)
        self.assertIn("kr_graphic|mask|board|F.Mask", dsn_text)
        self.assertNotIn("kr_graphic|mask|U-1|", dsn_text)  # allow_soldermask_bridges skipped
        # Composite netclass preserved for SIG_A (matched both HV and POWER)
        self.assertIn('(class "HV,POWER" SIG_A', dsn_text)
        # Cut-out hole in Edge.Cuts exported on layer "signal"
        self.assertIn('(keepout "" (polygon signal 0', dsn_text)
        # Refuses to overwrite input board
        with self.assertRaises(SystemExit):
            kr.prepare(self.pcb9, self.tmp.name)

    def test_export_for_routing_keeps_wiring_and_import_ses_roundtrip(self):
        kr.set_no_swig(True)
        dsn = os.path.join(self.tmp.name, "live.dsn")
        pours = kr.export_for_routing(self.pcb9, dsn, keep_pours=True)
        self.assertEqual(pours, ["GND"])
        with open(dsn, encoding="utf-8") as f:
            dsn_text = f.read()
        self.assertIn("(wire (path top_cu 300", dsn_text)
        self.assertIn("(via Via[0-2]_800:400_um  19000 -10000 (net SIG_A)(type route))", dsn_text)

        ses = os.path.join(self.tmp.name, "live.ses")
        with open(ses, "w", encoding="utf-8") as f:
            f.write("""(session live.ses
  (base_design live.dsn)
  (routes
    (resolution um 10)
    (library_out
      (padstack "Via[0-2]_800:400_um"
        (shape (circle top_cu 8000 0 0))
        (shape (circle bot_cu 8000 0 0))
        (attach off)
      )
    )
    (network_out
      (net SIG_A
        (wire (path top_cu 8000  70000 -100000  300000 -100000))
        (via "Via[0-2]_800:400_um" 300000 -100000)
      )
      (net SIG_B
        (wire (path bot_cu 3000  90000 -100000  90000 -120000  300000 -120000))
      )
    )
  )
)
""")
        routed = os.path.join(self.tmp.name, "routed9.kicad_pcb")
        kr.import_ses(self.pcb9, ses, routed)
        with open(routed, encoding="utf-8") as f:
            rtext = f.read()
        # Locked segment kept, unlocked replaced, temp keepout removed
        self.assertIn("44444444-4444-4444-8444-444444444443", rtext)
        self.assertNotIn("44444444-4444-4444-8444-444444444441", rtext)
        self.assertNotIn("kr_tmp_keepout:", rtext)
        self.assertIn('(layer "F.Cu") (net 2)', rtext)
        self.assertIn('(layer "B.Cu") (net 3)', rtext)
        # Deterministic: re-importing produces byte-identical output
        routed2 = os.path.join(self.tmp.name, "routed9_b.kicad_pcb")
        kr.import_ses(self.pcb9, ses, routed2)
        with open(routed2, encoding="utf-8") as f:
            self.assertEqual(rtext, f.read())

        # Copper stats and class width check without pcbnew
        stats = kr.copper_stats(routed)
        self.assertEqual(stats["tracks"], 4)  # 1 locked + 1 SIG_A + 2 SIG_B segments
        self.assertEqual(stats["vias"], 1)
        self.assertEqual(kr.class_width_issues(routed), [])

        # Finish routed board strips temp keepouts and copies rules
        fin = os.path.join(self.tmp.name, "fin.kicad_pcb")
        shutil.copyfile(self.pcb9, fin)
        kr.finish_routed_board(self.pcb9, fin)
        with open(fin, encoding="utf-8") as f:
            self.assertNotIn("kr_tmp_keepout:", f.read())
        self.assertTrue(os.path.exists(os.path.join(self.tmp.name, "fin.kicad_pro")))

    def test_kicad10_inline_nets_import_and_pads(self):
        kr.set_no_swig(True)
        p = kr.pads(self.pcb10)
        self.assertEqual(p["R1-1"], [[5000.0, -5000.0]])
        self.assertEqual(p["R1-2"], [[10000.0, -5000.0]])
        ses = os.path.join(self.tmp.name, "k10.ses")
        with open(ses, "w", encoding="utf-8") as f:
            f.write("""(session k10.ses
  (base_design k10.dsn)
  (routes
    (resolution um 10)
    (library_out)
    (network_out
      (net VCC
        (wire (path F.Cu 8000  50000 -50000  150000 -50000))
      )
    )
  )
)
""")
        out10 = os.path.join(self.tmp.name, "routed10.kicad_pcb")
        kr.import_ses(self.pcb10, ses, out10)
        with open(out10, encoding="utf-8") as f:
            rtext = f.read()
        self.assertIn('(net "VCC")', rtext)
        # Geometric connectivity verifies VCC is connected (0 open) and NET_1 has 1 open
        board = ns.parse_board(rtext, board_path=out10)
        self.assertEqual(ns.open_connections(board), 1)

    def test_tools_have_no_pcbnew_imports(self):
        for folder, _, files in os.walk(TOOLS):
            for filename in files:
                if not filename.endswith(".py"):
                    continue
                path = os.path.join(folder, filename)
                with open(path, encoding="utf-8-sig") as f:
                    tree = ast.parse(f.read(), filename=path)
                for node in ast.walk(tree):
                    if isinstance(node, ast.Import):
                        self.assertNotIn("pcbnew", [a.name.split(".")[0] for a in node.names], path)
                    elif isinstance(node, ast.ImportFrom):
                        self.assertNotEqual((node.module or "").split(".")[0], "pcbnew", path)

    def test_via_span_and_coincident_endpoints(self):
        text = """(kicad_pcb (version 20260206)
          (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (2 "B.Cu" signal))
          (footprint "X" (at 0 0)
            (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "N"))
            (pad "2" smd rect (at 6 0) (size 1 1) (layers "B.Cu") (net "N")))
          (segment (start 0 0) (end 3 0) (width 0.2) (layer "F.Cu") (net "N"))
          (segment (start 3 0) (end 6 0) (width 0.2) (layer "B.Cu") (net "N"))
          %s)"""
        for layer, groups in (("", [[0], [1]]), ("In1.Cu", [[0], [1]]), ("B.Cu", [[0, 1]])):
            via = f'(via (at 3 0) (size 0.6) (layers "F.Cu" "{layer}") (net "N"))' if layer else ""
            self.assertEqual(ns.pad_components(ns.parse_board(text % via)), {"N": groups})
        # A gap of 1 um must not join two pads.
        near = (text % "").replace("B.Cu", "F.Cu").replace("(start 3 0)", "(start 3.201 0)")
        self.assertEqual(ns.pad_components(ns.parse_board(near)), {"N": [[0], [1]]})

    def test_off_board_and_connection_counts_with_mock_cli(self):
        kr.set_no_swig(True)
        # 1. Below 499 cap: CLI counts used for both all and off-board-excluded copy
        calls = []

        def fake_cli(cmd, check=False, capture_output=True, text=True):
            calls.append(cmd)
            out_idx = cmd.index("--output") + 1
            board_arg = cmd[-1]
            is_onboard = os.path.basename(board_arg).startswith("onboard_")
            items = [{"items": []}] * (2 if is_onboard else 3)
            with open(cmd[out_idx], "w", encoding="utf-8") as f:
                json.dump({"violations": [], "unconnected_items": items}, f)
            return subprocess.CompletedProcess(cmd, 0, "", "")

        with mock.patch.object(kr, "run_hidden", side_effect=fake_cli):
            cc = kr.connection_counts(self.pcb9, refill=True)
        self.assertEqual(cc["unconnected_all"], 3)
        self.assertEqual(cc["unconnected"], 2)
        self.assertEqual([p["pad"] for p in cc["off_board_pads"]], ["J_OFF-1", "J_OFF-2"])
        self.assertTrue(any("--refill-zones" in c and "--save-board" in c for c in calls))
        report = {"unrouted_details": [{"net": "SIG_B", "explain": [{"pad": "R1-2"}]},
                                       {"net": "SIG_A", "explain": [{"pad": "R1-1@1"}]}]}
        with mock.patch.object(kr, "run_hidden", side_effect=fake_cli), \
                mock.patch.object(kr, "_pcbnew", side_effect=AssertionError("SWIG import")):
            snap = connectivity_score.extract_kicad_board_snapshot(self.pcb9, refill=True)
            routes = compare_routes.load_board(self.pcb9)
            _, tight, counts, pours = gap_report._board_evidence(self.pcb9, report, "", True)
        self.assertEqual(counts["excluded_by_net"], {"OFF_NET": 1})
        self.assertEqual(pours, {"GND"})
        self.assertEqual(tight, {("SIG_B", "R1-2"): None, ("SIG_A", "R1-1@1"): False})
        self.assertEqual(snap["kicad_unconnected"], 2)
        self.assertEqual(snap["unconnected_source"], "kicad-cli")
        self.assertEqual(snap["off_board_connections_excluded"], 1)
        self.assertEqual(len(snap["pad_groups_by_net"]["GND"]), 1)
        self.assertNotIn("OFF_NET", snap["pad_groups_by_net"])
        self.assertEqual(len(snap["item_nets"]), 5)
        self.assertEqual(routes["kicad_unconnected"], 3)
        self.assertEqual(routes["zone_nets"], ["GND"])
        self.assertEqual(routes["nets"]["GND"]["links"], [])
        sig = routes["nets"]["SIG_A"]
        self.assertEqual(sig["vias"][0]["layers"], ["top_cu", "gnd_plane", "bot_cu"])
        self.assertIn(["t0", "t1"], sig["links"])
        self.assertIn(["t1", "v0"], sig["links"])
        self.assertEqual(sig["tracks"][1]["mid"], [15, 11])
        self.assertTrue(all(c[-1] != self.pcb9 for c in calls))

        # 2. A list at the limit gives no total: the count is that of the board's copper.
        def fake_cli_capped(cmd, check=False, capture_output=True, text=True):
            out_idx = cmd.index("--output") + 1
            with open(cmd[out_idx], "w", encoding="utf-8") as f:
                json.dump({"violations": [], "unconnected_items": [{}] * ns.DRC_UNCONNECTED_CAP}, f)
            return subprocess.CompletedProcess(cmd, 0, "", "")

        with mock.patch.object(kr, "run_hidden", side_effect=fake_cli_capped), \
                mock.patch.object(ns, "DRC_UNCONNECTED_CAP", 2):
            cc_cap = kr.connection_counts(self.pcb9, refill=False)
        # OFF_NET has 2 off-board pads -> 1 connection excluded; GND pour connects R1-1 & U-1-1;
        # SIG_A has 3 pads with segment+arc+via; SIG_B has 3 unconnected pads (2 open)
        self.assertEqual(cc_cap["unconnected_all"] - cc_cap["unconnected"], 1)
        self.assertGreaterEqual(cc_cap["unconnected"], 2)
        self.assertEqual(cc_cap["unconnected_source"], "geometry")
        # A count below the length of the cut list is wrong. It must not become a score.
        with mock.patch.object(kr, "run_hidden", side_effect=fake_cli_capped):
            with self.assertRaisesRegex(SystemExit, "KiCad lists 499"):
                kr.connection_counts(self.pcb9, refill=False)

        # The second CLI call can also hit the cap after we exclude off-board pads.
        def capped_onboard_only(cmd, **kwargs):
            if os.path.basename(cmd[-1]).startswith("onboard_"):
                return fake_cli_capped(cmd, **kwargs)
            with open(cmd[cmd.index("--output") + 1], "w", encoding="utf-8") as f:
                json.dump({"unconnected_items": [{}]}, f)
            return subprocess.CompletedProcess(cmd, 0, "", "")

        with mock.patch.object(kr, "run_hidden", side_effect=capped_onboard_only), \
                mock.patch.object(ns, "DRC_UNCONNECTED_CAP", 2):
            snap = connectivity_score.extract_kicad_board_snapshot(self.pcb9)
        self.assertEqual(snap["unconnected_source"], "geometry")
        self.assertEqual(snap["kicad_unconnected_all"], 1)
        self.assertEqual(snap["kicad_unconnected"], cc_cap["unconnected"])

        # 3. Non-zero kicad-cli return raises SystemExit
        with mock.patch.object(kr, "run_hidden", return_value=subprocess.CompletedProcess([], 1, "", "boom")):
            with self.assertRaises(SystemExit):
                kr.connection_counts(self.pcb9)

    def test_move_part_board_copper_and_rule_corpus_noswig(self):
        kr.set_no_swig(True)
        moved = os.path.join(self.tmp.name, "moved9.kicad_pcb")
        nets = ic.move_part(self.pcb9, moved, "R1", 1.5, -2.0)
        self.assertEqual(nets, ["GND", "SIG_A", "SIG_B"])
        p_before = kr.pads(self.pcb9)["R1-1"][0]
        p_after = kr.pads(moved)["R1-1"][0]
        self.assertAlmostEqual(p_after[0] - p_before[0], 1500.0, places=3)
        self.assertAlmostEqual(p_after[1] - p_before[1], 2000.0, places=3)  # Y negated in DSN coords
        with self.assertRaises(SystemExit):
            ic.move_part(self.pcb9, moved, "NO_SUCH_PART", 1.0, 0.0)

        cu = ic.board_copper(self.pcb9)
        self.assertIn("SIG_A", cu)
        self.assertEqual(len(cu["SIG_A"]), 4)  # 2 segments + 1 arc + 1 via

        # Rule corpus make_variant & stand_in without pcbnew
        rc_dir = os.path.join(self.tmp.name, "rc")
        dst, chosen = rc.make_variant(self.pcb10, rc_dir)
        self.assertTrue(os.path.exists(dst))
        self.assertEqual(chosen["hv"], ["NET_1"])
        self.assertEqual(len(chosen["hv_gap_mm"]), 1)

        si_dir = os.path.join(self.tmp.name, "si")
        made = rc.stand_in(si_dir, [(self.pcb10, False)], widths=(0.8,), clearances=(1.0,))
        self.assertGreaterEqual(len(made), 2)

    def test_use_no_swig_switch_and_auto_fallback(self):
        kr.set_no_swig(None)
        with mock.patch.dict(os.environ, {"KR_NO_SWIG": "1"}):
            self.assertTrue(kr.use_no_swig())
        with mock.patch.dict(os.environ, {"KR_NO_SWIG": "0"}):
            self.assertFalse(kr.use_no_swig())
        # Auto fallback when pcbnew cannot be imported
        env = {k: v for k, v in os.environ.items() if k != "KR_NO_SWIG"}
        with mock.patch.dict(os.environ, env, clear=True):
            with mock.patch.object(kr, "_pcbnew", side_effect=ImportError("no pcbnew")):
                self.assertTrue(kr.use_no_swig())
            with mock.patch.object(kr, "_pcbnew", return_value=object()):
                self.assertFalse(kr.use_no_swig())

        # CLI --no-swig flag works on kicad_roundtrip.main and rule_corpus.main without touching pcbnew
        kr.set_no_swig(None)
        buf = io.StringIO()
        with mock.patch.object(kr, "_pcbnew", side_effect=AssertionError("pcbnew must not be called")):
            with contextlib.redirect_stdout(buf):
                code = kr.main(["kicad_roundtrip.py", "--no-swig", "pads", self.pcb10])
        self.assertEqual(code, 0)
        self.assertIn("R1-1", json.loads(buf.getvalue()))
        kr.set_no_swig(None)
        rc_cli_dir = os.path.join(self.tmp.name, "rc_cli")
        buf2 = io.StringIO()
        with mock.patch.object(kr, "_pcbnew", side_effect=AssertionError("pcbnew must not be called")):
            with contextlib.redirect_stdout(buf2), contextlib.redirect_stderr(io.StringIO()):
                code2 = rc.main(["rule_corpus.py", "--no-swig", rc_cli_dir, self.pcb10])
        self.assertEqual(code2, 0)
        self.assertIn("sample10-rules.kicad_pcb", buf2.getvalue())

    def test_import_ses_preserves_wire_endpoint_orientation(self):
        # Regression: sc.session_items(canonicalize=True) reversed segments with end < start in
        # DSN coords, moving KiCad DRC item positions on unchanged existing tracks.
        with open(self.pcb10, encoding="utf-8") as f:
            board_text = f.read()
        ses = (
            "(session test.ses\n"
            "  (base_design test.dsn)\n"
            "  (routes\n"
            "    (resolution um 10)\n"
            "    (parser (host_cad \"hyperroute\"))\n"
            "    (library_out)\n"
            "    (network_out\n"
            "      (net SIG_A\n"
            "        (wire (path F.Cu 2500 1473200 -704850 1452880 -725170))\n"
            "        (wire (path F.Cu 2500 1452880 -725170 1452880 -864870))\n"
            "      )\n"
            "    )\n"
            "  )\n"
            ")\n"
        )
        out = ns.import_ses_text(board_text, ses, board_path=self.pcb10)
        self.assertIn("(segment (start 147.32 70.485) (end 145.288 72.517)", out)
        self.assertIn("(segment (start 145.288 72.517) (end 145.288 86.487)", out)


class LiveNoSwigIntegration(unittest.TestCase):
    """Live KiCad 10.0.8 integration tests running in a fresh subprocess with pcbnew blocked."""

    @staticmethod
    def _live_prereqs():
        cli = shutil.which("kicad-cli")
        router = os.environ.get("KR_ROUTER", "")
        demos = {os.path.splitext(os.path.basename(p))[0]: p for p in bench.demo_boards()}
        if not cli:
            return None, "kicad-cli not found"
        if not router or not os.path.isfile(router):
            return None, "KR_ROUTER not set"
        if "ecc83-pp" not in demos or "pic_programmer" not in demos:
            return None, "KiCad demo boards not found"
        return (router, demos), None

    @unittest.skipUnless(shutil.which("kicad-cli"), "KiCad CLI not installed")
    def test_empty_designer_and_offline_controls_without_pcbnew(self):
        import paired_bench

        board = os.path.join(ROOT, "bench", "corpus", "krt", "qfn_underpad_coupling.kicad_pcb")
        with tempfile.TemporaryDirectory() as tmp, mock.patch.dict(sys.modules, {"pcbnew": None}), \
                mock.patch.dict(os.environ, KR_NO_SWIG="1"), mock.patch.object(kr, "_NO_SWIG", None):
            for mode, tool, replay in (("noop", connectivity_score, paired_bench),
                                       ("gold", paired_bench, connectivity_score)):
                path = os.path.join(tmp, mode + ".json")
                self.assertEqual(tool.main(["--mode", mode, board, "--json", path]), 0)
                with open(path, "rb") as stream:
                    original = stream.read()
                verdict = json.loads(original)["verdicts"][0]
                self.assertEqual((verdict["status"], verdict["kicad_open"]), ("passed", 0))
                with mock.patch.object(kr, "run_hidden", side_effect=AssertionError("CLI call")):
                    self.assertEqual(replay.main(["--rescore", path, "--json", path + ".copy"]), 0)
                with open(path + ".copy", "rb") as stream:
                    self.assertEqual(original, stream.read())

    def test_live_ecc83_and_incremental_pic_programmer_zero_pcbnew(self):
        prereqs, reason = self._live_prereqs()
        if reason:
            self.skipTest(reason)
        router, demos = prereqs
        with tempfile.TemporaryDirectory(prefix="hr-noswig-live-") as tmp:
            # Run ecc83-pp round trip and incremental_check on pic_programmer in a subprocess
            # that explicitly forbids importing pcbnew via sys.meta_path AND KR_NO_SWIG=1.
            script = (
                "import importlib.abc, json, os, sys\n"
                "class BlockPcbnew(importlib.abc.MetaPathFinder):\n"
                "    def find_spec(self, name, path, target=None):\n"
                "        if name == 'pcbnew' or name.startswith('pcbnew.'):\n"
                "            raise AssertionError('pcbnew import forbidden in no-swig test')\n"
                "sys.meta_path.insert(0, BlockPcbnew())\n"
                "sys.path.insert(0, sys.argv[1])\n"
                "import kicad_roundtrip as kr, incremental_check as ic, compare_routes, connectivity_score\n"
                "r = kr.run(sys.argv[2], os.path.join(sys.argv[4], 'ecc'), sys.argv[3], [])\n"
                "assert r['score']['routed'] == 20 and r['score']['unconnected'] == 0, r['score']\n"
                "assert not r['new_violations'], r['new_violations']\n"
                "path = os.path.join(sys.argv[4], 'ecc', 'ecc83-pp.routed.kicad_pcb')\n"
                "routes = compare_routes.load_board(path)\n"
                "assert routes['kicad_unconnected'] == 0 and compare_routes.board_stats(routes)['routed'] == 20\n"
                "score = connectivity_score.score_bench_run([r], os.path.dirname(path), compact_nets=True)\n"
                "assert not score['reconciliation_discrepancies'], score['reconciliation_discrepancies']\n"
                "inc = ic.run(sys.argv[5], sys.argv[3], 'Q1', 0.0, 3.0, os.path.join(sys.argv[4], 'inc'), max_seconds=10.0)\n"
                "assert not inc['failures'], inc['failures']\n"
                "assert 'pcbnew' not in sys.modules\n"
                "print(json.dumps({'ecc': r['score'], 'inc_unconn': inc['unconnected_rerouted']}))\n"
            )
            env = dict(os.environ, KR_NO_SWIG="1")
            proc = kr.run_hidden(
                [sys.executable, "-c", script, TOOLS, demos["ecc83-pp"], router, tmp, demos["pic_programmer"]],
                env=env, capture_output=True, text=True, check=False,
            )
            self.assertEqual(proc.returncode, 0, msg=f"stdout={proc.stdout}\nstderr={proc.stderr}")
            data = json.loads(proc.stdout.strip().splitlines()[-1])
            self.assertEqual(data["ecc"]["routed"], 20)
            self.assertEqual(data["inc_unconn"], 0)


def _copper_board(copper, pads=((0, 0), (6, 0))):
    """A board with one square 1 mm pad on net N at each position, and the given copper."""
    parts = "".join(f"""
  (footprint "P" (layer "F.Cu") (at {x} {y}) (property "Reference" "P{i}" (at 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "N")))""" for i, (x, y) in enumerate(pads))
    return f"""(kicad_pcb (version 20260206) (generator "test")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
  (gr_rect (start -10 -10) (end 120 120) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")){parts}
{copper})
"""


def _track(x0, y0, x1, y1, net="N"):
    return f'(segment (start {x0} {y0}) (end {x1} {y1}) (width 0.2) (layer "F.Cu") (net "{net}"))'


def _via(x, y, net="N", options=""):
    return f'(via (at {x} {y}) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") {options} (net "{net}"))'


def _arc(x0, y0, x1, y1, x2, y2):
    return f'(arc (start {x0} {y0}) (mid {x1} {y1}) (end {x2} {y2}) (width 0.2) (layer "F.Cu") (net "N"))'


def _pad(shape, x, y, options="", kind="smd", layers='"F.Cu"'):
    return (f'(footprint "Q" (layer "F.Cu") (at {x} {y} 30) (property "Reference" "Q1" (at 0 0) (layer "F.SilkS"))'
            f'(pad "1" {kind} {shape} (at 0 0 30) (size 1 1.6) {options} (layers {layers}) (net "N")))')


def _zone(*rects):
    """One zone on net N with a filled rectangle for each (x0, y0, x1, y1)."""
    def pts(x0, y0, x1, y1):
        return f"(pts (xy {x0} {y0}) (xy {x1} {y0}) (xy {x1} {y1}) (xy {x0} {y1}))"
    hull = pts(min(r[0] for r in rects), min(r[1] for r in rects), max(r[2] for r in rects), max(r[3] for r in rects))
    fills = " ".join(f'(filled_polygon (layer "F.Cu") {pts(*r)})' for r in rects)
    return (f'(zone (net "N") (layer "F.Cu") (hatch edge 0.5) (connect_pads yes (clearance 0.1)) (min_thickness 0.1) '
            f'(fill yes (thermal_gap 0.5) (thermal_bridge_width 0.5)) (polygon {hull}) {fills})')


def _graphic(kind, shape, fill, width=0.2):
    return f'({kind} {shape} (stroke (width {width}) (type solid)) {fill} (layer "F.Cu") (net "N"))'


_NO_RING = "(remove_unused_layers yes)"
_TO_RING = _track(0, 0, 2.65, 0) + _track(3.35, 0, 6, 0)
_FILL_TO_RING = _zone((-1, -1, 2.75, 1)) + _track(3, 0, 6, 0)
_HALF_ARC = _arc(0, 0, 0.87868, 2.12132, 3, 3)

# (what the copper is, the copper, open connections). Two pads with no copper have one open connection.
OPEN_CASES = [
    ("nothing", "", 1),
    ("a track that joins the pads", _track(0, 0, 6, 0), 0),
    ("an arc that joins the pads", _arc(0, 0, 3, 3, 6, 0), 0),
    ("a track without a pad", _track(0, 10, 6, 10), 2),
    ("a via without a pad", _via(3, 10), 2),
    ("a track and a via in contact, without a pad", _track(0, 10, 6, 10) + _via(3, 10), 2),
    ("two vias on a net without a pad", _via(3, 10, "M") + _via(6, 10, "M"), 2),
    ("a zone island without a pad", _zone((0, 10, 6, 12)), 1),
    ("a zone island with a via, without a pad", _zone((0, 10, 6, 12)) + _via(3, 11), 2),
    ("a via that only overlaps the edge of a zone island", _zone((0, 10, 6, 12)) + _via(3, 12.2), 2),
    ("a fill that joins the pads", _zone((-1, -1, 7, 1)), 0),
    ("a fill smaller than the pad it is in", _zone((-0.2, -0.2, 0.2, 0.2)) + _track(0, 0, 6, 0), 0),
    ("two islands of one zone that overlap", _zone((-1, -1, 3.5, 1), (3, -1, 7, 1)), 1),
    ("two zones that overlap", _zone((-1, -1, 3.5, 1)) + _zone((3, -1.5, 7, 0.5)), 0),
    ("a gap of 1 um", _track(0, 0, 2.8, 0) + _track(3.001, 0, 6, 0), 1),
    ("two vias that touch at one point", _track(0, 0, 2.7, 0) + _via(2.7, 0) + _via(3.3, 0) + _track(3.3, 0, 6, 0), 1),
    ("a line with a net", _graphic("gr_line", "(start 0 0) (end 6 0)", ""), 0),
    ("the stroke of a filled polygon", _graphic(
        "gr_poly", "(pts (xy 0.6 -1) (xy 5.4 -1) (xy 5.4 1) (xy 0.6 1))", "(fill yes)", 0.4), 0),
    ("the hole of an open polygon", _graphic(
        "gr_poly", "(pts (xy -2 -2) (xy 8 -2) (xy 8 2) (xy -2 2))", "(fill no)"), 2),
    # KiCad can remove the ring of a via. A track must then reach the hole, but a zone connects to the ring.
    ("tracks that reach the ring of a via", _TO_RING + _via(3, 0), 0),
    ("tracks that reach a removed ring", _TO_RING + _via(3, 0, options=_NO_RING), 2),
    ("tracks that reach a ring kept on the end layers", _TO_RING + _via(3, 0, options=_NO_RING + "(keep_end_layers yes)"), 0),
    ("a removed ring in a fill", _FILL_TO_RING + _via(3, 0, options=_NO_RING), 0),
    ("a removed ring in a fill that must not connect",
     _FILL_TO_RING + _via(3, 0, options=_NO_RING + "(zone_layer_connections)"), 1),
    ("a track that reaches the removed ring of a pad", _track(0, 0, 2.55, 0) + _pad(
        "circle", 3, 0, _NO_RING + "(drill 0.4)", "thru_hole", '"*.Cu"'), 2),
    # Copper that only touches a pad does not connect.
    ("a via that touches a rectangle", _via(5.2, 0) + _track(0, 0, 5.2, 0), 1),
    ("a via that touches a circle", _pad("circle", 3, 10) + _via(3.8, 10), 3),
    ("a via that overlaps a circle by 10 nm", _pad("circle", 3, 10) + _via(3.79999, 10), 2),
    ("a via 50 nm from the flat of an oval", _pad("oval", 3, 10) + _via(3.692863, 9.599975), 3),
    ("a via 50 nm from the flat of a round rectangle", _pad("roundrect", 3, 10, "(roundrect_rratio 0.25)") + _via(3.692863, 9.599975), 3),
    ("a via 1 um in the flat of a round rectangle",
     _pad("roundrect", 3, 10, "(roundrect_rratio 0.25)") + _via(3.691956, 9.6005), 2),
    ("a via at the round corner of a round rectangle", _pad("roundrect", 3, 10, "(roundrect_rratio 0.25)") + _via(3.95, 10.5), 2),
    ("a via beside a chamfered pad", _pad(
        "roundrect", 3, 10, "(roundrect_rratio 0) (chamfer_ratio 0.25) (chamfer top_right)") + _via(3.6, 9.6), 2),
    # Two arcs with one centre connect at a common end, but not across a small gap.
    ("two arcs with a common end", _HALF_ARC + _arc(3, 3, 5.12132, 2.12132, 6, 0), 0),
    ("two arcs with a gap of 1 um", _HALF_ARC + _arc(3.001, 3, 5.12132, 2.12132, 6, 0), 1),
    ("two arcs with one centre that overlap", _HALF_ARC + _arc(2.9, 2.998333, 5.12132, 2.12132, 6, 0), 0),
    ("two arcs with different centres and a small gap", _HALF_ARC + _arc(3.05, 3, 6, 3, 6, 0), 0),
    ("two arcs that cross", _arc(0, 0, 3, 3, 6, 0) + _arc(0, 4, 3, 1, 6, 4), 0),
    ("one arc inside a second arc", _arc(0, 0, 3, 3, 6, 0) + _arc(1, 0.5, 3, 2.5, 5, 0.5), 1),
    ("a straight track that touches an arc", _arc(0, 0, 3, 3, 6, 0) + _track(3, 3.2, 3, 6), 0),
    ("a straight track that crosses an arc", _arc(0, 0, 3, 3, 6, 0) + _track(3, 1, 3, 6), 0),
    ("a straight track beside an arc", _arc(0, 0, 3, 3, 6, 0) + _track(3, 3.21, 3, 6), 1),
    ("a via on an arc", _arc(0, 0, 3, 3, 6, 0) + _via(3, 3.35), 0),
    ("a via beside an arc", _arc(0, 0, 3, 3, 6, 0) + _via(3, 3.41), 1),
    ("an arc whose width only reaches the pads", _arc(0.55, 0, 3, 1, 5.45, 0), 2),
    ("an arc whose width only reaches a turned pad", _arc(3.6, 10, 5, 11, 6, 10) + _pad("rect", 3, 10), 2),
    ("an arc in a pad", _arc(2.9, 10, 3, 9.9, 3.1, 10) + _pad("oval", 3, 10), 2),
    ("a fill on an arc", _arc(0, 0, 3, 3, 6, 0) + _zone((2, 3.05, 4, 5)) + _track(3, 4, 3, 6), 0),
    ("an arc that is a full circle", _arc(0, 0, 6, 0, 0, 0), 0),
    ("an arc with almost no curve", _arc(0, 0, 3, 0, 6, 0), 0),
]


def _write_600_open(folder):
    """601 pads on net N, one track without a pad and one zone island: 601 open connections."""
    path = os.path.join(folder, "open600.kicad_pcb")
    pads = [(4 * (i % 25), 4 * (i // 25)) for i in range(601)]
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(_copper_board(_track(0, 110, 6, 110) + _zone((20, 110, 26, 112)), pads))
    return path


class OpenConnections(unittest.TestCase):
    """Plan item 222: the count where KiCad cuts its report short."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.addCleanup(kr.set_no_swig, None)

    def test_each_kind_of_copper(self):
        for what, copper, opens in OPEN_CASES:
            with self.subTest(what):
                self.assertEqual(ns.open_connections(ns.parse_board(_copper_board(copper))), opens)

    def test_an_excluded_pad_leaves_its_copper(self):
        board = ns.parse_board(_copper_board(_track(6, 0, 6, 5)))
        self.assertEqual(ns.open_connections(board), 1)
        self.assertEqual(ns.open_connections(board, frozenset([1])), 1)
        board = ns.parse_board(_copper_board(""))
        self.assertEqual(ns.open_connections(board, frozenset([1])), 0)

    def test_a_shape_that_the_reader_cannot_draw_stops_the_count(self):
        curve = _graphic("gr_curve", "(pts (xy 0 0) (xy 2 2) (xy 4 2) (xy 6 0))", "")
        with self.assertRaisesRegex(ValueError, "gr_curve on net N"):
            ns.open_connections(ns.parse_board(_copper_board(curve)))

    def test_bands_of_a_fill_agree_with_the_plain_polygon_test(self):
        ring = [(int(1000 * (50 + (40 if i % 2 else 20) * math.cos(i * math.pi / 60))),
                 int(1000 * (50 + (40 if i % 2 else 20) * math.sin(i * math.pi / 60)))) for i in range(120)]
        fill = ns._Fill(ring)
        self.assertGreater(len(fill.bands), 1)
        for x in range(0, 100000, 3700):
            for y in range(-3000, 104000, 3700):
                self.assertEqual(fill.contains((x, y)), ns._point_in_ring((x, y), ring), (x, y))
                near = any(ns._seg_seg_dist((x, y), (x + 900, y), a, b) < 500 for a, b in zip(ring, ring[1:] + ring[:1]))
                self.assertEqual(fill.meets_segment((x, y), (x + 900, y), 500), near, (x, y))

    def test_a_cut_report_gives_no_total(self):
        path = _write_600_open(self.tmp.name)
        listed = {"n": ns.DRC_UNCONNECTED_CAP}

        def cli(cmd, **kwargs):
            with open(cmd[cmd.index("--output") + 1], "w", encoding="utf-8") as f:
                json.dump({"violations": [], "unconnected_items": [{}] * listed["n"]}, f)
            return subprocess.CompletedProcess(cmd, 0, "", "")

        kr.set_no_swig(True)
        with mock.patch.object(kr, "run_hidden", side_effect=cli):
            counts, checked = kr.connection_counts(path), kr.drc(path)
            self.assertEqual((counts["unconnected"], counts["unconnected_all"], counts["unconnected_source"]),
                             (601, 601, "geometry"))
            self.assertEqual((checked["unconnected"], checked["unconnected_truncated"]), (None, True))
            score, _ = kr.scored(path, path, False, False)
            self.assertEqual(score["count_method"], {"connections": "geometry", "unconnected": "geometry"})
            self.assertEqual((score["connections"], score["routed"]), (601, 0))
            # One entry below the limit is a complete list.
            listed["n"] -= 1
            counts, checked = kr.connection_counts(path), kr.drc(path)
        self.assertEqual((counts["unconnected"], counts["unconnected_source"]), (498, "kicad-cli"))
        self.assertEqual((checked["unconnected"], checked["unconnected_truncated"]), (498, False))


def _have_kicad():
    try:
        import importlib
        importlib.import_module("pcbnew")
    except ImportError:
        return False
    return shutil.which("kicad-cli") is not None


@unittest.skipUnless(_have_kicad() or os.environ.get("KR_REQUIRE_LIVE") == "1", "KiCad not available")
class OpenConnectionsLive(unittest.TestCase):
    """The same boards through KiCad's own connectivity."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.addCleanup(kr.set_no_swig, None)

    def test_each_kind_of_copper_matches_pcbnew(self):
        kr.set_no_swig(False)
        for i, (what, copper, opens) in enumerate(OPEN_CASES):
            path = os.path.join(self.tmp.name, f"case{i}.kicad_pcb")
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(_copper_board(copper))
            with self.subTest(what):
                counts = kr.connection_counts(path)
                self.assertEqual((counts["unconnected"], counts["unconnected_source"]), (opens, "pcbnew"))

    def test_600_opens_and_an_island_without_a_pad(self):
        path = _write_600_open(self.tmp.name)
        kr.set_no_swig(False)
        native = kr.connection_counts(path)
        self.assertEqual(kr.drc(path)["unconnected_truncated"], True)
        kr.set_no_swig(True)
        counts = kr.connection_counts(path)
        self.assertEqual((native["unconnected"], counts["unconnected"]), (601, 601))
        self.assertEqual((native["unconnected_source"], counts["unconnected_source"]), ("pcbnew", "geometry"))


if __name__ == "__main__":
    unittest.main()
