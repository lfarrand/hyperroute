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
import dataclasses
import importlib.util
import io
import json
import math
import os
import re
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
\t\t(tenting back)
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


# Plan item 223: pads and rule areas that KiCad's DSN export writes as image keepouts, in a front
# footprint turned by 90 degrees and in a back footprint turned by 180 degrees. The drawing layer
# of type signal is the cause of the open connections that item 182 found on multichannel_mixer.
KEEPOUT_PADS = """
    (pad "" np_thru_hole circle (at 0 0 %(rot)d) (size 0.65 0.65) (drill 0.65) (layers "*.Cu" "*.Mask"))
    (pad "" np_thru_hole circle (at 0 6 %(rot)d) (size 0.7 0.7) (drill 0.7 (offset 0.3 0)) (layers "*.Cu" "*.Mask"))
    (pad "1" thru_hole circle (at 2 0 %(rot)d) (size 1 1) (drill 0.5) (layers "*.Cu" "*.Mask") (net "A"))
    (pad "1" thru_hole circle (at 4 0 %(rot)d) (size 0.8 0.8) (drill 0.8) (layers "*.Cu" "*.Mask") (net "A"))
    (pad "1" thru_hole circle (at 6 0 %(rot)d) (size 1 1) (drill 0.5) (layers "*.Cu" "*.Mask") (net "A"))
    (pad "2" smd rect (at 0 3 %(rot)d) (size 1 0.5) (layers "%(side)s.Cu" "%(side)s.Mask") (net "B"))
    (pad "" np_thru_hole oval (at 3 3 %(rot)d) (size 1.6 0.8) (drill oval 1.6 0.8) (layers "*.Cu" "*.Mask"))
    (pad "3" smd circle (at 5 3 %(rot)d) (size 0.4 0.4) (layers "%(side)s.Paste"))"""
FOOTPRINT_AREA = """
    (zone (net 0) (net_name "") (layers "%s") (hatch edge 0.5) (connect_pads (clearance 0)) (min_thickness 0.25)
      (keepout (tracks %s) (vias %s) (pads allowed) (copperpour allowed) (footprints allowed))
      (fill (thermal_gap 0.5) (thermal_bridge_width 0.5))
      (polygon (pts (xy %d 40) (xy %d 40) (xy %d 42) (xy %d 42))))"""


def keepout_board():
    """The item 223 fixture. It has no project file, so KiCad's default rules apply."""
    no, yes = "not_allowed", "allowed"
    areas = "".join(FOOTPRINT_AREA % (layer, tracks, vias, x, x + 3, x + 3, x) for layer, tracks, vias, x in (
        ("F.Cu", no, no, 5), ("B.Cu", no, yes, 10), ("In1.Cu", yes, no, 15), ("F.Cu", yes, yes, 20)))
    return """(kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0")
  (general (thickness 1.6)) (paper "A4")
  (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user)
    (3 "B.Mask" user) (5 "F.SilkS" user) (7 "B.SilkS" user) (13 "F.Paste" user) (15 "B.Paste" user)
    (25 "Edge.Cuts" user) (39 "User.1" signal))
  (setup (pad_to_mask_clearance 0))
  (gr_rect (start 0 0) (end 60 50) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))
  (footprint "Lib:Front" (layer "F.Cu") (at 15 15 90) (property "Reference" "J1" (at 0 0 90) (layer "F.SilkS"))%s%s)
  (footprint "Lib:Back" (layer "B.Cu") (at 40 30 180) (property "Reference" "J2" (at 0 0 180) (layer "B.SilkS"))%s)
)
""" % (KEEPOUT_PADS % {"rot": 90, "side": "F"}, areas, KEEPOUT_PADS % {"rot": 180, "side": "B"})


def dsn_geometry(text):
    """The pins, keepouts, via choices and net rules of a DSN in board coordinates (um, Y up).

    KiCad mirrors the image of a back footprint and `kicad_noswig` does not, so two exports can be
    compared only after their placements are applied. A shape is given as its layer number and box.
    """
    pcb = ns.sc.tree(text)[0]

    def section(node, name):
        return [c for c in node if isinstance(c, list) and c and c[0] == name]

    structure, library = section(pcb, "structure")[0], section(pcb, "library")[0]
    layers = [c[1] for c in section(structure, "layer")]

    def outline(shape):
        """Return (points, radius) of a circle, path, polygon or rect."""
        kind, v = shape[0], [float(x) for x in shape[2:] if not isinstance(x, list)]
        if kind == "circle":
            return [(v[1], v[2]) if len(v) > 2 else (0.0, 0.0)], v[0] / 2
        if kind == "rect":
            return [(v[0], v[1]), (v[2], v[1]), (v[2], v[3]), (v[0], v[3])], 0.0
        return list(zip(v[1::2], v[2::2])), v[0] / 2

    def turn(points, degrees):
        c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
        return [(x * c - y * s, x * s + y * c) for x, y in points]

    def boxes(shapes, move, back):
        """Return one (layer number, box) for each layer of the shapes that `move` puts on the board.
        KiCad joins the parts of a custom pad into one shape, and `kicad_noswig` writes each part."""
        found = {}
        for shape in shapes:
            points, r = outline(shape)
            points = move(points)
            xs, ys = [p[0] for p in points], [p[1] for p in points]
            layer = layers.index(shape[1])
            layer = len(layers) - 1 - layer if back else layer
            box = found.get(layer, (math.inf, math.inf, -math.inf, -math.inf))
            found[layer] = (min(box[0], min(xs) - r), min(box[1], min(ys) - r),
                            max(box[2], max(xs) + r), max(box[3], max(ys) + r))
        return sorted(found.items())

    padstacks = {p[1]: [s[1] for s in section(p, "shape")] for p in section(library, "padstack")}
    images = {i[1]: i for i in section(library, "image")}
    pins, keepouts = {}, []
    kinds = ("keepout", "via_keepout", "wire_keepout")
    for component in section(section(pcb, "placement")[0], "component"):
        image = images[component[1]]
        for place in section(component, "place"):
            ref, px, py, side, angle = place[1], float(place[2]), float(place[3]), place[4], float(place[5])
            back = side == "back"

            def to_board(points):
                return [(px + x, py + y) for x, y in turn([(-x if back else x, y) for x, y in points], angle)]

            for pin in section(image, "pin"):
                own = sum(float(r[1]) for r in section(pin, "rotate"))
                name, x, y = [t for t in pin[2:] if not isinstance(t, list)]
                at = (float(x), float(y))
                pins["%s-%s" % (ref, name)] = (to_board([at])[0], boxes(
                    padstacks[pin[1]], lambda pts: to_board([(at[0] + a, at[1] + b) for a, b in turn(pts, own)]), back))
            for kind in kinds:
                for area in section(image, kind):
                    keepouts += [(kind,) + b for b in boxes([area[-1]], to_board, back)]
    network, rules, net_pins = section(pcb, "network")[0], {}, {}
    for net in section(network, "net"):
        net_pins[net[1]] = [p for group in section(net, "pins") for p in group[1:]]
    for cls in section(network, "class"):
        rule, circuit = section(cls, "rule")[0], section(cls, "circuit")[0]
        for net in cls[2:]:
            if net_pins.get(net) if isinstance(net, str) else None:
                rules[net] = (float(section(rule, "width")[0][1]), float(section(rule, "clearance")[0][1]),
                              section(circuit, "use_via")[0][1])
    return {"layers": layers, "pins": pins, "keepouts": sorted(keepouts), "vias": section(structure, "via")[0][1:],
            "net_pins": net_pins, "rules": rules}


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
        # A board edge with a radius of 200 mm: 128 chords for a circle had an error of 60 um
        pts = ns._arc_points_nm((200_000_000, 0), (141_421_356, 141_421_356), (0, 200_000_000))
        sagitta = max(200e6 - math.hypot((a[0] + b[0]) / 2, (a[1] + b[1]) / 2) for a, b in zip(pts, pts[1:]))
        self.assertLessEqual(sagitta, ns.GRAPHIC_ARC_NM + 2)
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


class UnlockedTextPosition(unittest.TestCase):
    """Plan item 381: KiCad 7 writes `unlocked` in the position of a text, with or without an angle."""

    BOARD = """(kicad_pcb (version 20221018) (generator pcbnew)
  (general (thickness 1.6)) (paper "A4")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (37 "F.SilkS" user) (44 "Edge.Cuts" user))
  (net 0 "") (net 1 "N1")
  (gr_rect (start 0 0) (end 30 30) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
  (gr_text "A" (at 5 5 unlocked) (layer "F.SilkS"))
  (gr_text "B" (at 6 5 90 unlocked) (layer "F.SilkS"))
  (footprint "T:R" (layer "F.Cu") (tstamp 00000000-0000-0000-0000-000000000001) (at 10 10 90)
    (fp_text reference "R1" (at 0 1 unlocked) (layer "F.SilkS"))
    (fp_text value "1k" (at 0 2 90 unlocked) (layer "F.SilkS"))
    (property "Note" "C" (at 0 3 unlocked) (layer "F.SilkS"))
    (property "Other" "D" (at 0 4 90 unlocked) (layer "F.SilkS"))
    (pad "1" smd rect (at 1 0 90) (size 1 2) (layers "F.Cu") (net 1 "N1"))
    (pad "2" smd rect (at -1 0 90) (size 1 2) (layers "F.Cu") (net 1 "N1"))
  )
  (via (at 20 20) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
)
"""

    @classmethod
    def plain(cls, value):
        """The content of a reader result, without the parse tree and the source text, their offsets and hashes.

        A type that is not plain data is an error: its `repr()` can contain a memory address.
        """
        if isinstance(value, dict):
            return {str(cls.plain(k)): cls.plain(v) for k, v in value.items()
                    if k not in ("node", "root", "_root", "text", "start", "end")
                    and not str(k).endswith(("span", "sha256"))}
        if isinstance(value, (list, tuple)):
            return [cls.plain(v) for v in value]
        if dataclasses.is_dataclass(value) and not isinstance(value, type):
            return cls.plain(vars(value))
        if value is None or type(value) in (str, int, float, bool):
            return repr(value)
        raise AssertionError(f"the test cannot compare a value of the type {type(value).__name__}")

    def test_plain_refuses_an_object_without_plain_data(self):
        for value in (ns.parse_sexpr("(at 1 2)")[0], object(), {"a": [object()]}, {object(): 1}, {1, 2}, ns.SExpr):
            with self.assertRaisesRegex(AssertionError, "cannot compare a value of the type"):
                self.plain(value)

    def test_python_readers_and_writers_accept_the_word(self):
        import board_fact_verify
        import demo_placement_score
        import heldout_corpus
        import native_roundtrip_check
        import placement_eval
        import release_manifest
        import verify_power_refill
        import visual_report

        without = self.BOARD.replace(" unlocked)", ")")
        self.assertEqual(self.BOARD.count("unlocked"), 6)
        with tempfile.TemporaryDirectory() as tmp:
            def from_file(text):
                path = os.path.join(tmp, "board.kicad_pcb")
                with open(path, "w", encoding="utf-8", newline="\n") as f:
                    f.write(text)
                return {k: v for k, v in release_manifest.read_board(path).items() if k != "file"}

            readers = {
                "kicad_noswig": ns.parse_board,
                "board_fact_verify": lambda text: board_fact_verify.extract_native_board_facts(pcb_text=text),
                "demo_placement_score": demo_placement_score.extract_courtyard_boxes,
                "heldout_corpus": heldout_corpus.extract_board_geometry,
                "native_roundtrip_check": lambda text: native_roundtrip_check.extract_native_board(
                    text, board_name="board"),
                "placement_eval": placement_eval.parse_kicad_pcb,
                "release_manifest": from_file,
                "verify_power_refill": verify_power_refill.parse_kicad_pcb_text,
                "visual_report": visual_report.parse_kicad_pcb,
            }
            for name, read in readers.items():
                with self.subTest(reader=name):
                    # Keep the two results alive, so that two objects cannot have the same address.
                    result, expected = read(self.BOARD), read(without)
                    self.assertTrue(self.plain(result))
                    self.assertEqual(self.plain(result), self.plain(expected))

            # The two writers that move a part change its position only.
            src, dst = os.path.join(tmp, "src.kicad_pcb"), os.path.join(tmp, "dst.kicad_pcb")
            with open(src, "w", encoding="utf-8", newline="\n") as f:
                f.write(self.BOARD)
            ns.move_part(src, dst, "R1", 1, 0, copy_rules_fn=lambda *_: None)
            with open(dst, encoding="utf-8") as f:
                self.assertEqual(f.read(), self.BOARD.replace("(at 10 10 90)", "(at 11 10 90)"))
            moved = placement_eval.transform_footprint_pose(self.BOARD, "R1", x_mm=11)
            self.assertTrue(moved["ok"])
            self.assertEqual(moved["pcb_text"], self.BOARD.replace("(at 10 10 90)", "(at 11 10 90)"))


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
        reader = kr.BoardReader(True)
        out = os.path.join(self.tmp.name, "prep")
        stripped, dsn, pours = kr.prepare(self.pcb9, out, keep_pours=True, reader=reader)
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
            kr.prepare(self.pcb9, self.tmp.name, reader=reader)

    def test_export_for_routing_keeps_wiring_and_import_ses_roundtrip(self):
        reader = kr.BoardReader(True)
        dsn = os.path.join(self.tmp.name, "live.dsn")
        pours = kr.export_for_routing(self.pcb9, dsn, keep_pours=True, reader=reader)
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
        kr.import_ses(self.pcb9, ses, routed, reader=reader)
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
        kr.import_ses(self.pcb9, ses, routed2, reader=reader)
        with open(routed2, encoding="utf-8") as f:
            self.assertEqual(rtext, f.read())

        # Copper stats and class width check without pcbnew
        stats = kr.copper_stats(routed, reader=reader)
        self.assertEqual(stats["tracks"], 4)  # 1 locked + 1 SIG_A + 2 SIG_B segments
        self.assertEqual(stats["vias"], 1)
        self.assertEqual(kr.class_width_issues(routed, reader=reader), [])

        # Finish routed board strips temp keepouts and copies rules
        fin = os.path.join(self.tmp.name, "fin.kicad_pcb")
        shutil.copyfile(self.pcb9, fin)
        kr.finish_routed_board(self.pcb9, fin, reader=reader)
        with open(fin, encoding="utf-8") as f:
            self.assertNotIn("kr_tmp_keepout:", f.read())
        self.assertTrue(os.path.exists(os.path.join(self.tmp.name, "fin.kicad_pro")))

    def test_kicad10_inline_nets_import_and_pads(self):
        reader = kr.BoardReader(True)
        p = kr.pads(self.pcb10, reader=reader)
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
        kr.import_ses(self.pcb10, ses, out10, reader=reader)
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
        reader = kr.BoardReader(True)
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
            cc = kr.connection_counts(self.pcb9, refill=True, reader=reader)
        self.assertEqual(cc["unconnected_all"], 3)
        self.assertEqual(cc["unconnected"], 2)
        self.assertEqual([p["pad"] for p in cc["off_board_pads"]], ["J_OFF-1", "J_OFF-2"])
        self.assertTrue(any("--refill-zones" in c and "--save-board" in c for c in calls))
        report = {"unrouted_details": [{"net": "SIG_B", "explain": [{"pad": "R1-2"}]},
                                       {"net": "SIG_A", "explain": [{"pad": "R1-1@1"}]}]}
        with mock.patch.object(kr, "run_hidden", side_effect=fake_cli), mock.patch.dict(os.environ, KR_NO_SWIG="1"), \
                mock.patch.object(kr, "_pcbnew", side_effect=AssertionError("SWIG import")):
            snap = connectivity_score.extract_kicad_board_snapshot(self.pcb9, refill=True)
            routes = compare_routes.load_board(self.pcb9)
            _, tight, counts, pours = gap_report._board_evidence(self.pcb9, report, "", True, reader=reader)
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
            cc_cap = kr.connection_counts(self.pcb9, refill=False, reader=reader)
        # OFF_NET has 2 off-board pads -> 1 connection excluded; GND pour connects R1-1 & U-1-1;
        # SIG_A has 3 pads with segment+arc+via; SIG_B has 3 unconnected pads (2 open)
        self.assertEqual(cc_cap["unconnected_all"] - cc_cap["unconnected"], 1)
        self.assertGreaterEqual(cc_cap["unconnected"], 2)
        self.assertEqual(cc_cap["unconnected_source"], "geometry")
        # A count below the length of the cut list is wrong. It must not become a score.
        with mock.patch.object(kr, "run_hidden", side_effect=fake_cli_capped):
            with self.assertRaisesRegex(SystemExit, "KiCad lists 499"):
                kr.connection_counts(self.pcb9, refill=False, reader=reader)

        # The second CLI call can also hit the cap after we exclude off-board pads.
        def capped_onboard_only(cmd, **kwargs):
            if os.path.basename(cmd[-1]).startswith("onboard_"):
                return fake_cli_capped(cmd, **kwargs)
            with open(cmd[cmd.index("--output") + 1], "w", encoding="utf-8") as f:
                json.dump({"unconnected_items": [{}]}, f)
            return subprocess.CompletedProcess(cmd, 0, "", "")

        with mock.patch.object(kr, "run_hidden", side_effect=capped_onboard_only), \
                mock.patch.object(ns, "DRC_UNCONNECTED_CAP", 2), \
                mock.patch.dict(os.environ, KR_NO_SWIG="1"):
            snap = connectivity_score.extract_kicad_board_snapshot(self.pcb9)
        self.assertEqual(snap["unconnected_source"], "geometry")
        self.assertEqual(snap["kicad_unconnected_all"], 1)
        self.assertEqual(snap["kicad_unconnected"], cc_cap["unconnected"])

        # 3. Non-zero kicad-cli return raises SystemExit
        with mock.patch.object(kr, "run_hidden", return_value=subprocess.CompletedProcess([], 1, "", "boom")):
            with self.assertRaises(SystemExit):
                kr.connection_counts(self.pcb9, reader=reader)

    def test_move_part_board_copper_and_rule_corpus_noswig(self):
        reader = kr.BoardReader(True)
        moved = os.path.join(self.tmp.name, "moved9.kicad_pcb")
        nets = ic.move_part(self.pcb9, moved, "R1", 1.5, -2.0, reader=reader)
        self.assertEqual(nets, ["GND", "SIG_A", "SIG_B"])
        p_before = kr.pads(self.pcb9, reader=reader)["R1-1"][0]
        p_after = kr.pads(moved, reader=reader)["R1-1"][0]
        self.assertAlmostEqual(p_after[0] - p_before[0], 1500.0, places=3)
        self.assertAlmostEqual(p_after[1] - p_before[1], 2000.0, places=3)  # Y negated in DSN coords
        with self.assertRaises(SystemExit):
            ic.move_part(self.pcb9, moved, "NO_SUCH_PART", 1.0, 0.0, reader=reader)

        cu = ic.board_copper(self.pcb9, reader=reader)
        self.assertIn("SIG_A", cu)
        self.assertEqual(len(cu["SIG_A"]), 4)  # 2 segments + 1 arc + 1 via

        # Rule corpus make_variant & stand_in without pcbnew
        rc_dir = os.path.join(self.tmp.name, "rc")
        dst, chosen = rc.make_variant(self.pcb10, rc_dir, reader=reader)
        self.assertTrue(os.path.exists(dst))
        self.assertEqual(chosen["hv"], ["NET_1"])
        self.assertEqual(len(chosen["hv_gap_mm"]), 1)

        si_dir = os.path.join(self.tmp.name, "si")
        made = rc.stand_in(si_dir, [(self.pcb10, False)], widths=(0.8,), clearances=(1.0,), reader=reader)
        self.assertGreaterEqual(len(made), 2)

    def test_use_no_swig_switch_and_auto_fallback(self):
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
        buf = io.StringIO()
        with mock.patch.object(kr, "_pcbnew", side_effect=AssertionError("pcbnew must not be called")):
            with contextlib.redirect_stdout(buf):
                code = kr.main(["kicad_roundtrip.py", "--no-swig", "pads", self.pcb10])
        self.assertEqual(code, 0)
        self.assertIn("R1-1", json.loads(buf.getvalue()))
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


class KeepoutsAndDefaults(unittest.TestCase):
    """Plan item 223: the SWIG-free DSN has the keepouts and default rules of KiCad 10.0.9."""

    def test_keepouts_of_front_and_back_footprints(self):
        got = dsn_geometry(ns.export_dsn_text(keepout_board(), "k.dsn"))
        # A round pad with no copper ring, or on no copper layer, is no pin. It is a circle of the
        # hole and 0.05 mm on each side, on all copper layers: the net class gives the other 0.2 mm
        # of the hole clearance (plan item 384). The shape offset does not move it. The paste pad has
        # no hole, so it has no circle.
        circles = {(x, y, d) for x, y, d in (
            (15, -15, 750), (21, -15, 800), (15, -11, 900), (40, -30, 750), (40, -24, 800), (36, -30, 900))}
        found = [k for k in got["keepouts"] if k[0] == "keepout" and k[2][3] > -39000]
        self.assertEqual(len(found), 4 * len(circles))
        self.assertEqual({(layer, round((b[0] + b[2]) / 2000, 3), round((b[1] + b[3]) / 2000, 3), round(b[2] - b[0], 3))
                          for _, layer, b in found}, {(layer,) + c for c in circles for layer in range(4)})
        # The rule areas are already in board coordinates. An area that permits both is not written.
        self.assertEqual([k for k in got["keepouts"] if k[2][3] < -39000], [
            ("keepout", 0, (5000.0, -42000.0, 8000.0, -40000.0)),
            ("via_keepout", 1, (15000.0, -42000.0, 18000.0, -40000.0)),
            ("wire_keepout", 3, (10000.0, -42000.0, 13000.0, -40000.0))])
        # The duplicate number counts only the pads that are pins. The oval hole stays a pin.
        self.assertEqual({n: (round(at[0], 3), round(at[1], 3), [layer for layer, _ in shapes])
                          for n, (at, shapes) in got["pins"].items() if "nonum" not in n}, {
            "J1-1": (15000, -13000, [0, 1, 2, 3]), "J1-1@1": (15000, -9000, [0, 1, 2, 3]), "J1-2": (18000, -15000, [0]),
            "J2-1": (38000, -30000, [0, 1, 2, 3]), "J2-1@1": (34000, -30000, [0, 1, 2, 3]), "J2-2": (40000, -27000, [3])})
        self.assertEqual(sorted((round(at[0]), round(at[1])) for n, (at, _) in got["pins"].items() if "nonum" in n),
                         [(18000, -12000), (37000, -27000)])
        self.assertEqual(sorted(got["net_pins"]["A"]), ["J1-1", "J1-1@1", "J2-1", "J2-1@1"])

    def test_the_project_sets_the_hole_clearance(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "k.kicad_pcb")
            for clearance, diameters in ((0.0, {650, 700, 800}), (0.1, {650, 700, 800}), (0.4, {1050, 1100, 1200})):
                with open(os.path.join(tmp, "k.kicad_pro"), "w", encoding="utf-8") as f:
                    json.dump({"board": {"design_settings": {"rules": {"min_hole_clearance": clearance}}}}, f)
                got = dsn_geometry(ns.export_dsn_text(keepout_board(), "k.dsn", board_path=path))
                self.assertEqual({round(b[2] - b[0]) for kind, _, b in got["keepouts"]
                                  if kind == "keepout" and b[3] > -39000}, diameters)

    def test_default_class_values(self):
        got = dsn_geometry(ns.export_dsn_text(keepout_board(), "k.dsn"))
        self.assertEqual(set(got["rules"].values()), {(200.0, 200.0, "Via[0-3]_600:300_um")})
        default, _, classes = ns._parse_net_classes(
            {"net_settings": {"classes": [{"name": "HV", "clearance": 1}, {"name": "Default", "track_width": 0.3}, {}]}}, [])
        self.assertEqual((default["track_width_um"], default["clearance_um"], default["via_diameter_um"]), (300, 200, 600))
        # A class with no width of its own has the width of Default, also when it comes first.
        self.assertEqual((classes["HV"]["clearance_um"], classes["HV"]["track_width_um"], classes["HV"]["via_drill_um"]),
                         (1000, 300, 300))

    def test_import_keeps_the_layer_at_turned_back_pads(self):
        # Item 182's 17 open connections on multichannel_mixer: a drawing layer of type signal was a
        # copper layer in the DSN, so the session had tracks that KiCad does not connect.
        with tempfile.TemporaryDirectory() as tmp:
            board = os.path.join(tmp, "k.kicad_pcb")
            with open(board, "w", encoding="utf-8") as f:
                f.write(keepout_board())
            reader = kr.BoardReader(True)
            stripped, dsn = kr.prepare(board, os.path.join(tmp, "out"), reader=reader)
            with open(dsn, encoding="utf-8") as f:
                got = dsn_geometry(f.read())
            self.assertEqual(got["layers"], ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"])
            at = {n: "%d %d" % (round(p[0] * 10), round(p[1] * 10)) for n, (p, _) in got["pins"].items()}
            wires = [("B.Cu", "J2-1", "J2-1@1"), ("In1.Cu", "J2-1", "J1-1"), ("F.Cu", "J1-1", "J1-1@1")]
            ses = os.path.join(tmp, "k.ses")
            with open(ses, "w", encoding="utf-8") as f:
                f.write("(session k.ses (base_design k.dsn) (routes (resolution um 10) (library_out) (network_out (net A %s))))"
                        % " ".join("(wire (path %s 2000 %s %s))" % (layer, at[a], at[b]) for layer, a, b in wires))
            routed = os.path.join(tmp, "routed.kicad_pcb")
            kr.import_ses(stripped, ses, routed, reader=reader)
            with open(routed, encoding="utf-8") as f:
                board = ns.parse_board(f.read(), board_path=routed)
            self.assertEqual([len(group) for group in ns.pad_components(board)["A"]], [6])
            self.assertEqual(sorted(t["layer"] for t in board["tracks"]), ["B.Cu", "F.Cu", "In1.Cu"])


def graphic_shapes():
    """Copper shapes with each fill, with and without an outline width: (file text, x0, x1 of the copper in mm, and
    whether the centre is copper). KiCad draws an unfilled shape of width 0 with a 0.1 mm line."""
    geometry = {"poly": "(pts (xy 10 10) (xy 20 10) (xy 20 15) (xy 10 15))", "rect": "(start 10 10) (end 20 15)",
                "circle": "(center 15 12.5) (end 20 12.5)", "line": "(start 10 12) (end 20 12)",
                "arc": "(start 10 12) (mid 15 7) (end 20 12)"}
    for shape, points in geometry.items():
        for fill in (None,) if shape in ("line", "arc") else ("yes", "no", "hatch", None):
            for width in (0.2, 0):
                filled = fill in ("yes", "hatch") or fill is None and (
                    shape == "poly" or shape in ("rect", "circle") and not width)
                grow = (width or (0 if filled else 0.1)) / 2
                text = "(gr_%s %s (stroke (width %s) (type solid))%s (layer \"F.Cu\"))" % (
                    shape, points, width, " (fill %s)" % fill if fill else "")
                yield text, 10 - grow, 20 + grow, filled


class GraphicOutlines(unittest.TestCase):
    """Plan item 223: copper graphics include their outline width, as in KiCad."""

    def test_fill_and_outline_width(self):
        for text, x0, x1, filled in graphic_shapes():
            with self.subTest(text):
                polys = ns._graphic_to_polygons_nm(ns.parse_sexpr(text)[0])
                box = ns._bbox_of_polys(polys)
                self.assertAlmostEqual(box[0] / 1e6, x0, delta=0.006)
                self.assertAlmostEqual(box[2] / 1e6, x1, delta=0.006)
                self.assertEqual(any(ns._point_in_ring((15e6, 12.5e6), p) for p in polys), filled)

    def test_turned_footprint_polygon(self):
        node = ns.parse_sexpr("(fp_poly (pts (xy 0 0) (xy 4 0) (xy 4 1) (xy 0 1)) (stroke (width 0.11) (type solid))"
                              " (fill yes) (layer \"F.Cu\"))")[0]
        box = ns._bbox_of_polys(ns._graphic_to_polygons_nm(node, 10_000_000, 20_000_000, 90.0))
        for got, want in zip(box, (9.945, 15.945, 11.055, 20.055)):
            self.assertAlmostEqual(got / 1e6, want, delta=0.006)


class ReaderIsolation(unittest.TestCase):
    """Plan item 223: a caller's choice of reader does not reach another caller."""

    def test_each_reader_keeps_its_own_choice(self):
        free, swig, auto = kr.BoardReader(True), kr.BoardReader(False), kr.BoardReader()
        with mock.patch.dict(os.environ, KR_NO_SWIG="0"):
            self.assertEqual([kr.use_no_swig(r) for r in (free, swig, auto, None)], [True, False, False, False])
        with mock.patch.dict(os.environ, KR_NO_SWIG="1"):
            self.assertEqual([kr.use_no_swig(r) for r in (swig, free, auto, None)], [False, True, True, True])
        with self.assertRaises(AttributeError):
            free.no_swig = False

    def test_a_command_line_choice_does_not_outlive_the_command(self):
        env = {k: v for k, v in os.environ.items() if k != "KR_NO_SWIG"}
        with tempfile.TemporaryDirectory() as tmp, mock.patch.dict(os.environ, env, clear=True):
            board = os.path.join(tmp, "k.kicad_pcb")
            with open(board, "w", encoding="utf-8") as f:
                f.write(keepout_board())
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(kr.main(["kicad_roundtrip.py", "--no-swig", "pads", board]), 0)
                self.assertEqual(rc.main(["rule_corpus.py", "--no-swig", os.path.join(tmp, "rc"), board]), 0)
            self.assertIsNone(kr.no_swig_requested())

    def test_importing_a_tool_does_not_select_a_reader(self):
        # qualify_optional_modes selected the SWIG-free reader for the whole process at its import.
        script = ("import os, sys\nos.environ.pop('KR_NO_SWIG', None)\nsys.path.insert(0, sys.argv[1])\n"
                  "import kicad_roundtrip as kr\nimport demo_placement_score, gap_report, incremental_check\n"
                  "import qualify_optional_modes, rule_corpus\nassert kr.no_swig_requested() is None\n")
        proc = kr.run_hidden([sys.executable, "-c", script, TOOLS], capture_output=True, text=True, check=False)
        self.assertEqual(proc.returncode, 0, proc.stderr)


PCBNEW_PADS = """
import json, sys
import pcbnew
board = pcbnew.LoadBoard(sys.argv[1])
print(json.dumps([[p.GetPosition().x, p.GetPosition().y, p.GetDrillSize().x, p.GetDrillSize().y,
                   [pcbnew.BOARD.GetStandardLayerName(n) for n in p.GetLayerSet().CuStack()
                    if board.IsLayerEnabled(n)], p.GetNetname()]
                  for f in board.GetFootprints() for p in f.Pads()]))
"""


@unittest.skipUnless(importlib.util.find_spec("pcbnew"), "KiCad's Python module is not installed")
class LiveSwigParity(unittest.TestCase):
    """Plan item 223: both export paths give the same geometry. `pcbnew` runs in its own process,
    because an import here would change the automatic reader selection of the next test module."""

    maxDiff = 4000

    def swig(self, args):
        proc = kr.run_hidden([sys.executable] + args, env=dict(os.environ, KR_NO_SWIG="0"), capture_output=True,
                             text=True, check=False)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        return proc.stdout

    def assert_box(self, want, got, tolerance, what):
        self.assertEqual(want[0], got[0], what)
        for a, b in zip(want[1], got[1]):
            self.assertAlmostEqual(a, b, delta=tolerance, msg=what)

    def check_board(self, board, keepouts, pads):
        with tempfile.TemporaryDirectory(prefix="hr-parity-") as tmp:
            out = json.loads(self.swig([os.path.join(TOOLS, "kicad_roundtrip.py"), "prepare", board,
                                        os.path.join(tmp, "swig")]).strip().splitlines()[-1])
            _, dsn = kr.prepare(board, os.path.join(tmp, "free"), reader=kr.BoardReader(True))
            texts = []
            for path in (out["dsn"], dsn):
                with open(path, encoding="utf-8") as f:
                    texts.append(f.read())
        want, got = (dsn_geometry(t) for t in texts)
        self.assertEqual(want["layers"], got["layers"])
        self.assertEqual(want["vias"][0], got["vias"][0])
        self.assertEqual(want["rules"], got["rules"])
        # Names of unnumbered pins differ, so match pins by position and layers.
        self.assertEqual(len(want["pins"]), len(got["pins"]))
        rest, same = dict(got["pins"]), {}
        for name, (at, shapes) in want["pins"].items():
            layers = [layer for layer, _ in shapes]
            match = next((n for n, (p, s) in rest.items() if math.dist(p, at) < 0.5 and [x for x, _ in s] == layers), None)
            self.assertIsNotNone(match, "%s at %s" % (name, at))
            for a, b in zip(shapes, rest.pop(match)[1]):
                self.assert_box(a, b, 3.0, name)  # KiCad puts the polygon of an arc outside the arc
            same[match] = name
        self.assertEqual({n: sorted(p) for n, p in want["net_pins"].items() if p},
                         {n: sorted(same[x] for x in p) for n, p in got["net_pins"].items() if p})
        self.assertEqual(len(want["keepouts"]), keepouts)
        self.assertEqual([k[0] for k in want["keepouts"]], [k[0] for k in got["keepouts"]])
        for a, b in zip(want["keepouts"], got["keepouts"]):
            self.assert_box(a[1:], b[1:], 0.5, a[0])
        # The DSN has no drill data for a pin, so compare the drills of the board readers.
        with open(board, encoding="utf-8") as f:
            parsed = ns.parse_board(f.read(), board_path=board)
        mine = [[*p["pos_nm"], *p["shape"]["drill_nm"], p["cu_layers"], p["net"]]
                for fp in parsed["footprints"] for p in fp["pads"]]
        self.assertEqual(sorted(json.loads(self.swig(["-c", PCBNEW_PADS, board]))), sorted(mine))
        self.assertEqual(len(mine), pads)

    def test_keepout_fixture(self):
        with tempfile.TemporaryDirectory() as tmp:
            board = os.path.join(tmp, "k.kicad_pcb")
            with open(board, "w", encoding="utf-8") as f:
                f.write(keepout_board())
            self.check_board(board, 6 * 4 + 3, 16)
            # The project gives the hole clearance, and class HV gives only its own clearance.
            default = {"name": "Default", "track_width": 0.35, "clearance": 0.21, "via_diameter": 0.7, "via_drill": 0.35}
            with open(os.path.join(tmp, "k.kicad_pro"), "w", encoding="utf-8") as f:
                json.dump({"board": {"design_settings": {"rules": {"min_hole_clearance": 0.4}}},
                           "net_settings": {"classes": [{"name": "HV", "clearance": 1.0, "priority": 0}, default],
                                            "netclass_patterns": [{"netclass": "HV", "pattern": "A"}]}}, f)
            self.check_board(board, 6 * 4 + 3, 16)

    def test_graphic_outlines(self):
        script = ("import json, sys, pcbnew\n"
                  "for path in sys.argv[1:]:\n"
                  "    item = list(pcbnew.LoadBoard(path).GetDrawings())[0]\n"
                  "    s = pcbnew.SHAPE_POLY_SET()\n"
                  "    item.TransformShapeToPolygon(s, pcbnew.F_Cu, 0, 5000, pcbnew.ERROR_OUTSIDE)\n"
                  "    b = s.BBox()\n"
                  "    print(json.dumps([b.GetLeft() / 1e6, b.GetRight() / 1e6,"
                  " s.Contains(pcbnew.VECTOR2I(15000000, 12500000))]))\n")
        shapes = list(graphic_shapes())
        with tempfile.TemporaryDirectory() as tmp:
            paths = [os.path.join(tmp, "%d.kicad_pcb" % i) for i in range(len(shapes))]
            for path, shape in zip(paths, shapes):
                with open(path, "w", encoding="utf-8") as f:
                    f.write("(kicad_pcb (version 20260206) (generator \"pcbnew\") (general (thickness 1.6)) (layers"
                            " (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user)) %s)" % shape[0])
            lines = self.swig(["-c", script] + paths).strip().splitlines()[-len(shapes):]
        for (text, x0, x1, filled), line in zip(shapes, lines):
            left, right, centre = json.loads(line)
            self.assertAlmostEqual(left, x0, delta=0.006, msg=text)
            self.assertAlmostEqual(right, x1, delta=0.006, msg=text)
            self.assertEqual(centre, filled, text)

    def test_rp2350_fpga_eensy(self):
        self.check_board(os.path.join(ROOT, "bench", "corpus", "krt", "rp2350_fpga_eensy_prePlane.kicad_pcb"), 31, 475)

    def test_multichannel_mixer(self):
        demos = {os.path.basename(p): p for p in bench.demo_boards()}
        if "multichannel_mixer-unrouted.kicad_pcb" not in demos:
            self.skipTest("KiCad demo boards not found")
        self.check_board(demos["multichannel_mixer-unrouted.kicad_pcb"], 0, 327)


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
                mock.patch.dict(os.environ, KR_NO_SWIG="1"):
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
_CIRCLE_CONTACT = _track(0, 0, 3, 0) + _pad(
    "custom", 3, 0, "(options (anchor rect)) (primitives (gr_circle (center 0 0) (end 1.5 0) (width 0.3) (fill yes)))")


def _layer_board(kind, layers, track_layer):
    drill = "(drill 0.4)" if kind.endswith("thru_hole") else ""
    pad = _pad("rect", 0, 0, drill, kind, layers)
    track = _track(0, 0, 6, 0).replace("F.Cu", track_layer)
    text = _copper_board(pad + track, [(6, 0)]).replace('(layers "F.Cu")', f'(layers "{track_layer}")', 1)
    return text.replace('(2 "B.Cu"', '(4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu"')


def _pad_and_curve_cases():
    for kind, layers, track, opens in (
            ("thru_hole", '"F.Cu"', "In1.Cu", 0),
            ("thru_hole", '"F&B.Cu"', "In2.Cu", 0),
            ("smd", '"F&B.Cu"', "B.Cu", 1),
            ("smd", '"F&B.Cu"', "F.Cu", 0),
            ("smd", '"B.Cu" "In1.Cu"', "In1.Cu", 0),
            ("smd", '"B.Cu" "In1.Cu"', "B.Cu", 1),
            ("np_thru_hole", '"*.Cu"', "B.Cu", 1)):
        yield f"{kind} on {layers}, track on {track}", _layer_board(kind, layers, track), opens

    # The first edge within reach changes as the pad moves. The centreline enters
    # the pad by 0.30, 0.10 and 0.05 mm. Then only the stroke overlaps.
    # The last case leaves 0.05 mm of clear space beyond the stroke.
    for y, opens in ((2.2, 0), (2.4, 1), (2.45, 0), (2.55, 1), (2.65, 1)):
        yield f"arc at y={y}", _copper_board(_arc(15, 0, 17, 2, 19, 0), [(15, 0), (17, y)]), opens

    arc = _pad("custom", 10, 10, "(options (clearance outline) (anchor rect))"
               " (primitives (gr_arc (start 0 0) (mid 3 3) (end 6 0) (width 0.3)))")
    # The pad is turned 30 degrees. Test the bend and the middle of the chord.
    bend = _copper_board(arc + _track(14.098, 11.098, 19, 11.098), [(19, 11.098)])
    yield "custom arc", bend, 0
    # The same bend overlaps the first side of a square, without a centreline crossing there.
    yield "custom arc at square", _copper_board(arc, [(14.098, 11.098)]), 1
    yield "custom arc with default width", bend.replace("(width 0.3)", "(width 0)"), 0
    yield "custom arc chord", _copper_board(arc, [(12.598, 8.5)]), 1
    upright = arc.replace("0 30)", "0 0)").replace("(mid 3 3) (end 6 0)", "(mid 2 -2) (end 4 0)")
    yield "custom arc end", _copper_board(upright, [(14, 10)]), 0
    yield "custom arc stroke", _copper_board(upright + _track(12, 7.8, 12, 5), [(12, 5)]), 0
    yield "beside custom arc", _copper_board(upright + _track(12, 7.7, 12, 5), [(12, 5)]), 1
    curve = _graphic("gr_curve", "(pts (xy 0 0) (xy 0 4) (xy 6 4) (xy 6 0))", "")
    yield "Bezier bend", _copper_board(curve, [(0, 0), (3, 3)]), 0
    yield "Bezier chord", _copper_board(curve, [(0, 0), (3, 0)]), 1
    yield "Bezier stroke", _copper_board(curve, [(0, 0), (3, 3.55)]), 0
    yield "beside Bezier", _copper_board(curve, [(0, 0), (3, 3.65)]), 1


def _pad_and_curve_formats():
    """Exercise each case with both layer numberings, and the curved copper on either face."""
    for name, text, opens in _pad_and_curve_cases():
        for face in ("front", "back"):
            if face == "back":
                if "In1.Cu" in text:
                    # Turn over the footprint, keeping the explicit test layers.
                    text = text.replace('(footprint "Q" (layer "F.Cu")', '(footprint "Q" (layer "B.Cu")')
                else:
                    text = text.replace('(layer "F.Cu")', '(layer "B.Cu")').replace('(layers "F.Cu")', '(layers "B.Cu")')
            yield ("KiCad 10", face, name), text, opens
            old = (text.replace("20260206", "20240108").replace('(2 "B.Cu"', '(31 "B.Cu"')
                   .replace('(4 "In1.Cu"', '(1 "In1.Cu"').replace('(6 "In2.Cu"', '(2 "In2.Cu"')
                   .replace('(25 "Edge.Cuts" user))', '(44 "Edge.Cuts" user)) (net 1 "N")')
                   .replace('(net "N")', '(net 1)'))
            old = re.sub(r'(\(layers [^)]*\)) \(net 1\)', r'\1 (net 1 "N")', old)
            yield ("KiCad 8", face, name), old, opens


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
    ("a track that reaches inside a filled circle", _CIRCLE_CONTACT + _track(4.59, 0, 6, 0), 0),
    ("a track that touches only the circle stroke", _CIRCLE_CONTACT + _track(4.61, 0, 6, 0), 1),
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

    def test_each_kind_of_copper(self):
        for what, copper, opens in OPEN_CASES:
            with self.subTest(what):
                self.assertEqual(ns.open_connections(ns.parse_board(_copper_board(copper))), opens)

    def test_pad_layers_and_curves(self):
        for what, text, opens in _pad_and_curve_formats():
            with self.subTest(what):
                board = ns.parse_board(text)
                self.assertEqual(ns.open_connections(board), opens)
                self.assertEqual(len(ns.pad_components(board)["N"]), opens + 1)

    def test_dsn_pad_layers(self):
        def geometry(kind, layers):
            return dsn_geometry(ns.export_dsn_text(_layer_board(kind, layers, "In1.Cu"), "test"))

        plated = geometry("thru_hole", '"F.Cu"')
        self.assertEqual([l for l, box in plated["pins"]["Q1-1"][1]], [0, 1, 2, 3])
        surface = geometry("smd", '"B.Cu" "In1.Cu"')
        self.assertEqual([l for l, box in surface["pins"]["Q1-1"][1]], [1])
        self.assertEqual([(kind, l) for kind, l, box in surface["keepouts"]], [("keepout", 3)])

    def test_dsn_curves(self):
        cases = {name: text for name, text, _ in _pad_and_curve_cases()}
        dsn = ns.export_dsn_text(cases["custom arc"], "test")
        _, boxes = dsn_geometry(dsn)["pins"]["Q1-1"]
        # The end of the 0.3 mm stroke is at (15.196, 7) mm before the DSN flips Y.
        self.assertAlmostEqual(boxes[0][1][3], -6850, delta=1)
        narrow = ns.export_dsn_text(cases["custom arc with default width"], "test")
        self.assertAlmostEqual(dsn_geometry(narrow)["pins"]["Q1-1"][1][0][1][3], -6950, delta=1)
        with self.assertRaisesRegex(ValueError, "custom pad arc"):
            ns.parse_board(cases["custom arc"].replace("(mid 3 3)", ""))
        curve = cases["Bezier bend"]
        keepouts = ns._extract_graphic_keepouts(ns.parse_board(curve))
        self.assertEqual(len(keepouts), 1)
        self.assertTrue(any(ns._point_in_ring((3000000, 3000000), p) for p in keepouts[0]["polygons"]))
        self.assertIn("(keepout", ns.export_dsn_text(curve, "test"))

    def test_turned_footprint_curve(self):
        graphic = _graphic("fp_curve", "(pts (xy 0 0) (xy 0 4) (xy 6 4) (xy 6 0))", "")
        text = _copper_board(f'(footprint "Q" (layer "F.Cu") (at 10 20 90) {graphic})', ())
        keepouts = ns._extract_graphic_keepouts(ns.parse_board(text))
        self.assertEqual(len(keepouts), 1)
        self.assertTrue(any(ns._point_in_ring((13000000, 17000000), p) for p in keepouts[0]["polygons"]))
        self.assertFalse(any(ns._point_in_ring((10000000, 17000000), p) for p in keepouts[0]["polygons"]))

    def test_an_excluded_pad_leaves_its_copper(self):
        board = ns.parse_board(_copper_board(_track(6, 0, 6, 5)))
        self.assertEqual(ns.open_connections(board), 1)
        self.assertEqual(ns.open_connections(board, frozenset([1])), 1)
        board = ns.parse_board(_copper_board(""))
        self.assertEqual(ns.open_connections(board, frozenset([1])), 0)

    def test_a_shape_that_the_reader_cannot_draw_stops_the_count(self):
        curve = _graphic("gr_curve", "(pts (xy 0 0) (xy 2 2) (xy 6 0))", "")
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

        sample_open = {
            "type": "unconnected_items",
            "severity": "error",
            "items": [{"description": "Pad 1 [N] of R1 on F.Cu", "pos": {"x": 1.0, "y": 2.0}}],
        }

        def cli(cmd, **kwargs):
            with open(cmd[cmd.index("--output") + 1], "w", encoding="utf-8") as f:
                json.dump(
                    {
                        "coordinate_units": "mm",
                        "included_severities": ["error", "warning"],
                        "violations": [],
                        "unconnected_items": [sample_open] * listed["n"],
                    },
                    f,
                )
            return subprocess.CompletedProcess(cmd, 0, "", "")

        reader = kr.BoardReader(True)
        with mock.patch.object(kr, "run_hidden", side_effect=cli):
            counts, checked = kr.connection_counts(path, reader=reader), kr.drc(path)
            self.assertEqual((counts["unconnected"], counts["unconnected_all"], counts["unconnected_source"]),
                             (601, 601, "geometry"))
            self.assertEqual((checked["unconnected"], checked["unconnected_truncated"]), (None, True))
            score, _ = kr.scored(path, path, False, False, reader=reader)
            self.assertEqual(score["count_method"], {"connections": "geometry", "unconnected": "geometry"})
            self.assertEqual((score["connections"], score["routed"]), (601, 0))
            # One entry below the limit is a complete list.
            listed["n"] -= 1
            counts, checked = kr.connection_counts(path, reader=reader), kr.drc(path)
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

    def test_each_kind_of_copper_matches_pcbnew(self):
        for i, (what, copper, opens) in enumerate(OPEN_CASES):
            path = os.path.join(self.tmp.name, f"case{i}.kicad_pcb")
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(_copper_board(copper))
            with self.subTest(what):
                counts = kr.connection_counts(path, reader=kr.BoardReader(False))
                self.assertEqual((counts["unconnected"], counts["unconnected_source"]), (opens, "pcbnew"))

    def test_pad_layers_and_curves_match_kicad(self):
        for i, (what, text, opens) in enumerate(_pad_and_curve_formats()):
            path = os.path.join(self.tmp.name, f"pad-curve{i}.kicad_pcb")
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
            with self.subTest(what):
                counts = kr.connection_counts(path, reader=kr.BoardReader(False))
                self.assertEqual((counts["unconnected"], counts["unconnected_source"]), (opens, "pcbnew"))

    def test_600_opens_and_an_island_without_a_pad(self):
        path = _write_600_open(self.tmp.name)
        native = kr.connection_counts(path, reader=kr.BoardReader(False))
        self.assertEqual(kr.drc(path)["unconnected_truncated"], True)
        counts = kr.connection_counts(path, reader=kr.BoardReader(True))
        self.assertEqual((native["unconnected"], counts["unconnected"]), (601, 601))
        self.assertEqual((native["unconnected_source"], counts["unconnected_source"]), ("pcbnew", "geometry"))


class ReaderFaults(unittest.TestCase):
    @staticmethod
    def board(pads="", edges=None):
        if edges is None:
            edges = '(gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts"))'
        return ('(kicad_pcb (version 20240108) (generator pcbnew) '
                '(layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user)) '
                f'(net 0 "") (net 1 "SIG") {edges} {pads})')

    @staticmethod
    def part(ref, x, kind="rect", extra="", side="F", angle=0):
        return (f'(footprint "X" (layer "{side}.Cu") (at {x} 10) '
                f'(property "Reference" "{ref}") '
                f'(pad "1" smd {kind} (at 0 0 {angle}) (size 2 1) '
                f'(layers "{side}.Cu") (net 1 "SIG") {extra}))')

    def test_trapezoid_corners(self):
        # KiCad 10.0.9, local points in um with Y up. Rotation in DSN is anticlockwise.
        for side in ("F", "B"):
            for delta, corners in (
                ("0 0.8", [(-600, 500), (600, 500), (1400, -500), (-1400, -500)]),
                ("0.4 0", [(-1000, 700), (1000, 300), (1000, -300), (-1000, -700)]),
            ):
                for angle in range(0, 360, 90):
                    with self.subTest(side=side, delta=delta, angle=angle):
                        part = self.part("D1", 10, "trapezoid", f"(rect_delta {delta})", side, angle)
                        dsn = ns.export_dsn_text(self.board(part), "board.dsn")
                        points = " ".join(f"{x} {y}" for x, y in corners)
                        self.assertIn(f"(polygon {side}.Cu 0 {points}", " ".join(dsn.split()))
                        corners = [(-y, x) for x, y in corners]

    def test_custom_pad_includes_filled_stroke(self):
        for kind, points in (("rect", "(start -1.5 -1) (end 1.5 1)"),
                             ("poly", "(pts (xy -1.5 -1) (xy 1.5 -1) (xy 1.5 1) (xy -1.5 1))"),
                             ("circle", "(center 0 0) (end 1.5 0)")):
            for width in (0, 0.3):
                with self.subTest(kind=kind, width=width):
                    extra = (f"(options (anchor rect)) (primitives (gr_{kind} {points} "
                             f"(width {width}) (fill yes)))")
                    text = self.board(self.part("J1", 10, "custom", extra))
                    dsn = " ".join(ns.export_dsn_text(text, "board.dsn").split())
                    if kind == "circle":
                        self.assertIn("(shape (circle F.Cu 3000))", dsn)
                        self.assertEqual("(circle F.Cu 3300 10000 -10000)" in dsn, bool(width))
                        if width:
                            self.assertIn('keepout "kr_graphic|copper|J1|F.Cu|net=534947"', dsn)
                    else:
                        self.assertIn("(polygon F.Cu 0 -1500 1000 1500 1000", dsn)
                        self.assertEqual(dsn.count("(path F.Cu 300 "), 4 if width else 0)
                        if width:
                            shape = ns.parse_board(text)["pads"][0]["shape"]
                            edge = ((8500000, 11000000), (8500000, 9000000), 150000)
                            self.assertIn(("round", edge), shape["parts"])
                            self.assertLessEqual(min(x for ring in shape["polys"] for x, _ in ring), 8350000)
                            self.assertIn("(path F.Cu 300 -1500 -1000 -1500 1000)", dsn)

    def test_circle_stroke_keeps_other_nets_out_without_extending_the_contact(self):
        for width, outside in ((0.3, 0.18), (0.8, 0.32)):
            for angle, side in ((0, "F"), (90, "B")):
                with self.subTest(width=width, angle=angle):
                    extra = (f"(options (anchor circle)) (primitives (gr_circle (center 2 0) "
                             f"(end 0 0) (width {width}) (fill yes)))")
                    pad = self.part("A", 10, "custom", extra, side, angle)
                    pos = "12000 -10000" if not angle else "10000 -8000"
                    dsn = ns.export_dsn_text(self.board(pad), "board.dsn")
                    self.assertIn(f"(circle {side}.Cu {int(4000 + width * 1000)} {pos})", dsn)
                    for reach, opens in ((0.09, 0), (0.11, 1), (outside, 1)):
                        start = f"{14 + reach} 10" if not angle else f"10 {6 - reach}"
                        end = "17 10" if not angle else "10 3"
                        track = f'(segment (start {start}) (end {end}) (width 0.2) (layer "{side}.Cu") (net 1))'
                        self.assertEqual(ns.open_connections(ns.parse_board(self.board(pad + track))), opens)

    def test_empty_and_duplicate_references_keep_all_pads(self):
        parts = "".join(self.part(ref, x) for x, ref in enumerate(("", "U", "U", "", "U@1", "REF@1"), 5))
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            dsn = ns.export_dsn_text(self.board(parts), "board.dsn")
            self.assertEqual(dsn, ns.export_dsn_text(self.board(parts), "board.dsn"))
        for x, ref in enumerate(("REF@2", "U", "U@2", "REF@3", "U@1", "REF@1"), 5):
            self.assertIn(f"(place {ref} {x}000 -10000", dsn)
            self.assertIn(f"{ref}-1", dsn)
        for ref in ("REF@2", "REF@3"):
            self.assertIn(ref, err.getvalue())

    def test_unnamed_graphic_does_not_take_a_pad_name(self):
        logo = '(footprint "Logo" (layer "F.Cu") (at 5 5) (property "Reference" ""))'
        with contextlib.redirect_stderr(io.StringIO()) as err:
            dsn = ns.export_dsn_text(self.board(logo + self.part("", 10)), "board.dsn")
        self.assertIn("(place REF@1 10000 -10000", dsn)
        self.assertNotIn("REF@2", dsn)
        self.assertIn("footprint 2", err.getvalue())

    def test_failed_export_restores_empty_references(self):
        board, fp, exporter = mock.Mock(), mock.Mock(), mock.Mock()
        fp.GetReference.return_value = ""
        logo = mock.Mock()
        logo.GetReference.return_value = ""
        logo.GetPadCount.return_value = 0
        fp.GetPadCount.return_value = 1
        board.GetFootprints.return_value = [logo, fp]
        exporter.ExportSpecctraDSN.return_value = False
        with mock.patch.object(kr, "partial_rule_area_keepouts", return_value=[]), \
                mock.patch.object(kr, "pad_clearance_constants", return_value=[]), \
                mock.patch.object(kr, "graphic_keepout_dsn_lines", return_value=[]), \
                mock.patch.object(kr, "track_arcs_to_chords"), contextlib.redirect_stderr(io.StringIO()):
            with self.assertRaisesRegex(SystemExit, "ExportSpecctraDSN failed"):
                kr.export_dsn(exporter, board, "example.dsn")
        logo.SetReference.assert_not_called()
        self.assertEqual(fp.SetReference.call_args_list, [mock.call("REF@1"), mock.call("")])

    def test_legacy_members_replace_patterns_but_keep_assignments(self):
        settings = {"meta": {"version": 2}, "classes": [
            {"name": "Default"}, {"name": "Wide", "nets": ["SIG"], "priority": 9, "track_width": 0.5},
            {"name": "Other", "priority": 0, "track_width": 0.3}],
            "netclass_patterns": [{"pattern": "S*", "netclass": "Other"}]}
        pro = {"net_settings": settings}
        self.assertEqual(ns._parse_net_classes(pro, ["SIG", "S2"])[1],
                         {"SIG": ["Wide"], "S2": ["Default"]})
        settings["netclass_assignments"] = {"SIG": ["Other"]}
        with tempfile.TemporaryDirectory() as tmp:
            for first, names, width in (("Wide", ["Wide", "Other"], 500), ("Other", ["Other", "Wide"], 300)):
                with self.subTest(first=first):
                    self.assertEqual(ns._parse_net_classes(pro, ["SIG"])[1]["SIG"], names)
                    with open(os.path.join(tmp, "b.kicad_pro"), "w", encoding="utf-8") as f:
                        json.dump(pro, f)
                    dsn = ns.export_dsn_text(self.board(self.part("R1", 10)), "b.dsn",
                                             os.path.join(tmp, "b.kicad_pcb"))
                    self.assertIn(f'(class "{",".join(names)}" SIG', dsn)
                    self.assertIn(f"(width {width})", dsn)
                    settings["classes"].reverse()
        settings["meta"]["version"] = 3
        self.assertEqual(ns._parse_net_classes(pro, ["SIG"])[1]["SIG"], ["Other"])

    def test_outline_chaining_limit_and_lost_outer(self):
        for gap in (0.01, 0.010001, 0.04):
            edges = "".join(f'(gr_line (start {a}) (end {b}) (width 0.05) (layer "Edge.Cuts"))'
                            for a, b in (("10 10", "40 10"), (f"{40 + gap:.6f} 10", "40 30"),
                                         ("40 30", "10 30"), ("10 30", "10 10")))
            edges += '(gr_rect (start 23 15) (end 25 17) (layer "Edge.Cuts"))'
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                text = self.board(self.part("R1", 15), edges)
                dsn = ns.export_dsn_text(text, "board.dsn")
            self.assertEqual(dsn.count("(boundary"), 1)
            self.assertIn('(keepout "" (polygon signal', dsn)
            if gap == 0.01:
                self.assertEqual(err.getvalue(), "")
                self.assertIn("10000 -10000", dsn)
            else:
                self.assertIn("Edge.Cuts", err.getvalue())
                self.assertIn("(40, 10) mm", err.getvalue())
                self.assertIn("9975 -9975", dsn)


if __name__ == "__main__":
    unittest.main()
