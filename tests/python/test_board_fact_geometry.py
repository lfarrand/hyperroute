# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The copper that connects in tools/board_fact_verify.py (Plan item 389).

Each point of the item has one board, in the layer numbers of KiCad 8 (B.Cu is 31) and of KiCad 9 and 10
(B.Cu is 2). Each case is one net of that board. The live test compares the open nets with the DRC of
KiCad 10, and the facts before and after KiCad saves the board.
"""
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.normpath(os.path.join(HERE, "..", "..", "tools")))

import board_fact_verify as bfv  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402

REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"
STACK = ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"]
# name: (version of the file format, numbers of the copper layers, Edge.Cuts and F.Fab)
FORMS = {
    "KiCad 8": ("20240108", (0, 1, 2, 31, 44, 49)),
    "KiCad 9": ("20241229", (0, 4, 6, 2, 25, 35)),
}


# An item of a case is a function of the start of its row, and of the number and the name of its net.
def pad(ref, x, y, layers="F.Cu", shape="rect", size=(1, 1), angle=0, more="", kind="smd", head="footprint",
        turn=0):
    """One footprint that has one pad. KiCad 5 and before write "module". `turn` is the angle of the footprint."""
    texts = 'property "Reference"', 'property "Value"'
    if head == "module":
        texts = "fp_text reference", "fp_text value"
    return lambda row, num, name: (
        '(%s "t:u" (layer "F.Cu") (at %s %s %s) (%s "%s%d" (at 0 0 0) (layer "F.Fab")) '
        '(%s "V" (at 0 0 0) (layer "F.Fab")) '
        '(pad "1" %s %s (at 0 0 %s) (size %s %s) (layers %s) %s (net %d "%s")))' % (
            head, x, row + y, turn, texts[0], ref, num, texts[1], kind, shape, angle, *size, " ".join('"%s"' % l for l in layers.split()), more,
            num, name))


def hole(ref, x, y, layers="*.Cu", kind="thru_hole", more=""):
    return pad(ref, x, y, layers, "circle", (1.6, 1.6), more="(drill 0.6) " + more, kind=kind)


def trapezoid(delta, angle=0):
    return pad("A", 10, 0, shape="trapezoid", size=(2, 2), angle=angle, more="(rect_delta %s)" % delta)


AREA = ((8, -2), (22, -2), (22, 2), (8, 2))
BARE = "(remove_unused_layers yes) (keep_end_layers yes)"


def track(x0, y0, x1, y1, layer="F.Cu", width=0.25):
    return lambda row, num, name: '(segment (start %s %s) (end %s %s) (width %s) (layer "%s") (net %d))' % (
        x0, row + y0, x1, row + y1, width, layer, num)


def arc(x0, y0, x1, y1, x2, y2, layer="F.Cu", width=0.25):
    return lambda row, num, name: '(arc (start %s %s) (mid %s %s) (end %s %s) (width %s) (layer "%s") (net %d))' % (
        x0, row + y0, x1, row + y1, x2, row + y2, width, layer, num)


def stub(x, y):
    """A track that starts at this point and goes away from pad A at (10, 0), to pad B."""
    length = math.hypot(x - 10, y)
    end = round(x + 3 * (x - 10) / length, 3), round(y + 3 * y / length, 3)
    return track(x, y, *end, width=0.2), pad("B", *end, shape="circle", size=(0.4, 0.4))


def via(x, y, top="F.Cu", bottom="B.Cu", kind="", more="", size=0.6, drill=0.3):
    return lambda row, num, name: '(via %s (at %s %s) (size %s) (drill %s) (layers "%s" "%s") %s (net %d))' % (
        kind, x, row + y, size, drill, top, bottom, more, num)


def graphic(kind, points, layer="F.Cu"):
    """A drawing on copper that has a net. The points are in the row of the case."""
    return lambda row, num, name: '(gr_%s %s (stroke (width 0.2) (type solid)) %s (layer "%s") (net %d))' % (
        kind, re.sub(r"(\S+)\)", lambda m: "%s)" % (row + float(m[1])), points),
        "" if kind == "line" else "(fill none)", layer, num)


def rect(x0, y0, x1, y1):
    return (x0, y0), (x1, y0), (x1, y1), (x0, y1)


def zone(outline, layers="F.Cu", fills=(), more="", state=""):
    """`fills` has pairs of a layer and a ring."""
    def pts(ring, row):
        return "(pts %s)" % " ".join("(xy %s %s)" % (x, row + y) for x, y in ring)
    return lambda row, num, name: (
        '(zone (net %d) (net_name "%s") (layers %s) (hatch edge 0.5) (connect_pads yes (clearance 0.2)) '
        '(min_thickness 0.2) (filled_areas_thickness no) (fill %s (thermal_gap 0.3) (thermal_bridge_width 0.3)) %s '
        '(polygon %s) %s)' % (
            num, name, " ".join('"%s"' % l for l in layers.split()), state or ("yes" if fills else ""), more,
            pts(outline, row),
            " ".join('(filled_polygon (layer "%s") %s)' % (layer, pts(ring, row)) for layer, ring in fills)))


def primitive_cases():
    shapes = {"circle": "(center 2 0) (end 0 0)", "rect": "(start 0 -2) (end 4 2)",
              "poly": "(pts (xy 0 -2) (xy 4 -2) (xy 4 2) (xy 0 2))"}
    cases = {}
    for kind, points in shapes.items():
        for fill in ("yes", "no"):
            for angle in (0, 90):
                more = (f"(options (clearance outline) (anchor circle))"
                        f" (primitives (gr_{kind} {points} (width 0.3) (fill {fill})))")
                a = pad("A", 10, 0, shape="custom", size=(0.6, 0.6), angle=angle, more=more)
                for where, distance, groups in (("center", 2, 1 if fill == "yes" else 2),
                                                ("rim", 4 if kind == "circle" else 4.18, 1), ("gap", 4.3, 2)):
                    x, y = (10, -distance) if angle else (10 + distance, 0)
                    contact = [pad("B", x, y)] if where == "center" else stub(x, y)
                    cases[f"{kind} fill {fill} at {angle} {where}"] = ([a, *contact], groups)
    return cases


def circle_contacts():
    """Track reaches measured from the nominal circle, in mm. Its radius is 0.10 mm."""
    cases = {}
    for fill in ("no", "yes"):
        for angle in (0, 90):
            for distance in (0, 0.05, 0.09, 0.11, 0.15, 0.18, 0.20, 0.24, 0.26, 0.30, 0.32):
                width = 0.8 if distance == 0.32 else 0.3
                more = (f"(options (clearance outline) (anchor circle))"
                        f" (primitives (gr_circle (center 2 0) (end 0 0) (width {width}) (fill {fill})))")
                a = pad("A", 10, 0, shape="custom", size=(0.6, 0.6), angle=angle, more=more)
                x, y = (10, -4 - distance) if angle else (14 + distance, 0)
                key = f"circle {fill} angle {angle} gap {distance}"
                cases[key] = ([a, *stub(x, y)], 1 if distance < 0.10 else 2)
                if distance == 0.18:
                    cases[key + " with second track"] = ([a, *stub(x, y), track(10, 0, x, y)], 1)
    return cases


def board(form, cases):
    """The cases {net name: (items, number of pad groups)} in rows of 10 mm."""
    version, numbers = FORMS[form]
    layers = " ".join('(%d "%s" %s)' % (n, name, "signal" if name in STACK else "user")
                      for n, name in zip(numbers, [*STACK, "Edge.Cuts", "F.Fab"]))
    nets = list(enumerate(cases, 1))
    return '''(kicad_pcb (version %s) (generator "pcbnew") (generator_version "%s")
  (general (thickness 1.6)) (paper "A4")
  (layers %s)
  (setup (pad_to_mask_clearance 0))
  (net 0 "") %s
  %s
  (gr_rect (start 0 0) (end 60 %d) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts")))
''' % (version, form[-1] + ".0", layers, " ".join('(net %d "%s")' % net for net in nets),
       "\n  ".join(item(10 * num, num, name) for num, name in nets for item in cases[name][0]), 10 * len(nets) + 20)


# {point of the item: {name of the case, which is its net: (items, number of pad groups)}}
CASES = {
    "custom strokes": primitive_cases(),
    "circle contacts": circle_contacts(),
    "small dimensions": {
        "upper left corner of a trapezoid": (
            [trapezoid("0 1"), pad("B", 8.9, -0.9, size=(0.2, 0.2))], 2),
        "4 um track gap": ([pad("A", 10, 0), track(10, 0, 19.496, 0, width=0.004), pad("B", 20, 0)], 2),
        "4 um track overlap": ([pad("A", 10, 0), track(10, 0, 19.499, 0, width=0.004), pad("B", 20, 0)], 1),
        "60 um via gap": ([pad("A", 10, 0), track(10, 0, 15, 0), via(15, 0, size=0.06, drill=0.03),
                           track(15, 0.064, 20, 0.064, "B.Cu", 0.04), pad("B", 20, 0, "B.Cu")], 2),
        "60 um via overlap": ([pad("A", 10, 0), track(10, 0, 15, 0), via(15, 0, size=0.06, drill=0.03),
                               track(15, 0.045, 20, 0.045, "B.Cu", 0.04), pad("B", 20, 0, "B.Cu")], 1),
    },
    "layers": {
        "a through via and an inner track": (
            [pad("A", 10, 0), track(10, 0, 15, 0), via(15, 0), track(15, 0, 25, 0, "In2.Cu"), via(25, 0),
             track(25, 0, 30, 0), pad("B", 30, 0)], 1),
        "a blind via that reaches the inner track": (
            [pad("A", 10, 0), track(10, 0, 15, 0), via(15, 0, "F.Cu", "In1.Cu", "blind"),
             track(15, 0, 25, 0, "In1.Cu"), via(25, 0), track(25, 0, 30, 0), pad("B", 30, 0)], 1),
        "a blind via that stops before the inner track": (
            [pad("A", 10, 0), track(10, 0, 15, 0), via(15, 0, "F.Cu", "In1.Cu", "blind"),
             track(15, 0, 25, 0, "In2.Cu"), via(25, 0), track(25, 0, 30, 0), pad("B", 30, 0)], 2),
        "a buried via that does not reach a pad": (
            [pad("A", 10, 0), via(10, 0, "In1.Cu", "In2.Cu", "blind"), track(10, 0, 20, 0, "In1.Cu"),
             via(20, 0), pad("B", 20, 0)], 2),
    },
    "arcs": {
        "an arc between two tracks": (
            [pad("A", 10, 0), track(10, 0, 15, 0), arc(15, 0, 17, 2, 19, 0), track(19, 0, 30, 0), pad("B", 30, 0)], 1),
        "an arc that meets a pad between its ends": ([pad("A", 15, 0), arc(15, 0, 17, 2, 19, 0), pad("B", 17, 2.2)], 1),
        "a pad on the chord of an arc": ([pad("A", 15, 0), arc(15, 0, 17, 2, 19, 0), pad("B", 17, 0)], 2),
        "an arc on a different layer": ([pad("A", 15, 0), arc(15, 0, 17, 2, 19, 0, "B.Cu"), pad("B", 19, 0)], 2),
        "an arc and a via": ([pad("A", 15, 0), arc(15, 0, 17, 2, 19, 0), via(17, 2), arc(17, 2, 18, 3, 19, 2, "In1.Cu"),
                              via(19, 2), pad("B", 19, 2, "B.Cu")], 1),
        "tracks that only touch": ([pad("A", 10, 0), track(10, 0, 20, 0), track(12, 0.25, 20, 0.25),
                                    pad("B", 20, 1, size=(1, 1.3))], 2),
    },
    "footprints": {
        "module and footprint": ([pad("A", 10, 0, head="module"), track(10, 0, 20, 0), pad("B", 20, 0)], 1),
        "two modules without a track": ([pad("A", 10, 0, head="module"), pad("B", 20, 0, head="module")], 2),
        "footprints that are turned": (
            [pad("A", 10, 0, turn=270, angle=270), track(10, 0, 20, 0), pad("B", 20, 0, turn=180, angle=180),
             pad("C", 15, 0, turn=-180, angle=180)], 1),
    },
    "F&B.Cu": {
        "a plated pad connects on the back": ([hole("A", 10, 0, "F&B.Cu"), track(10, 0, 20, 0, "B.Cu"), hole("B", 20, 0)], 1),
        # KiCad reads each plated pad as a pad on all copper layers.
        "a plated pad connects on an inner layer": (
            [hole("A", 10, 0, "F&B.Cu"), track(10, 0, 20, 0, "In1.Cu"), hole("B", 20, 0, "F.Cu")], 1),
        "a pad without a hole does not reach the back": (
            [pad("A", 10, 0), track(10, 0, 20, 0, "B.Cu"), hole("B", 20, 0, "F&B.Cu")], 2),
        # A pad without a plated hole does not connect its layers. KiCad uses the first of them.
        "a pad on two layers connects on the first": ([pad("A", 10, 0, "F&B.Cu"), track(10, 0, 20, 0), pad("B", 20, 0)], 1),
        "a pad on two layers does not connect on the second": (
            [pad("A", 10, 0, "F&B.Cu"), track(10, 0, 20, 0, "B.Cu"), pad("B", 20, 0, "B.Cu")], 2),
        "a hole that is not plated": (
            [hole("A", 10, 0, "F&B.Cu", kind="np_thru_hole"), track(10, 0, 20, 0, "B.Cu"), hole("B", 20, 0)], 2),
        "a zone": (
            [pad("A", 10, 0), pad("B", 20, 0), pad("C", 10, 2, "B.Cu"), pad("D", 20, 2, "B.Cu"), via(15, 0),
             zone(rect(8, -2, 22, 4), "F&B.Cu", [(l, rect(8, -2, 22, 4)) for l in ("F.Cu", "B.Cu")])], 1),
    },
    # The track has a width of 0.2 mm in the cases below, and its end is a half circle.
    "pads": {
        "the corner of a square pad": ([pad("A", 10, 0), *stub(10.55, 0.55)], 1),
        "the corner of a round pad": ([pad("A", 10, 0, shape="circle"), *stub(10.55, 0.55)], 2),
        "the corner of a round rectangle": (
            [pad("A", 10, 0, shape="roundrect", more="(roundrect_rratio 0.5)"), *stub(10.5, 0.5)], 2),
        "the side of a long pad": ([pad("A", 10, 0, size=(3, 0.5)), *stub(10, 0.8)], 2),
        "the end of a long pad": ([pad("A", 10, 0, size=(3, 0.5)), *stub(11.5, 0)], 1),
        "the end of a turned pad": ([pad("A", 10, 0, size=(3, 0.5), angle=90), *stub(10, 1.5)], 1),
        "beside a turned oval pad": ([pad("A", 10, 0, size=(3, 0.5), angle=90, shape="oval"), *stub(11, 0)], 2),
        "a pad with an offset from its hole": (
            [pad("A", 10, 0, "*.Cu", "oval", (3, 1.4), more="(drill 0.6 (offset 1 0))", kind="thru_hole"), *stub(12.4, 0)], 1),
        "a pad with an offset, the other side": (
            [pad("A", 10, 0, "*.Cu", "oval", (3, 1.4), more="(drill 0.6 (offset 1 0))", kind="thru_hole"), *stub(9.2, 0)], 2),
        # rect_delta 0 1: the side at the top has 1 mm, and the side at the bottom has 3 mm.
        "the wide side of a trapezoid": ([trapezoid("0 1"), *stub(11.3, 0.9)], 1),
        "the narrow side of a trapezoid": ([trapezoid("0 1"), *stub(11.1, -0.9)], 2),
        "the wide side of a turned trapezoid": ([trapezoid("0 1", 90), *stub(10.9, -1.3)], 1),
        "the narrow side of a turned trapezoid": ([trapezoid("0 1", 90), *stub(9.1, -1.1)], 2),
        # rect_delta 1 0: the side on the left has 3 mm, and the side on the right has 1 mm.
        "the long left side of a trapezoid": ([trapezoid("1 0"), *stub(9.1, 1.3)], 1),
        "the short right side of a trapezoid": ([trapezoid("1 0"), *stub(10.9, 1.1)], 2),
        "a trapezoid turned by 45 degrees": ([trapezoid("0 1", 45), *stub(11.6, -0.3)], 1),
        "a trapezoid with an offset from its hole": (
            [pad("A", 10, 0, "*.Cu", "trapezoid", (2, 2), more="(rect_delta 0 1) (drill 0.6 (offset 0 1))",
                 kind="thru_hole"), *stub(11.3, 1.9)], 1),
        "a custom pad": ([pad("A", 10, 0, shape="custom", more="(options (clearance outline) (anchor circle)) (primitives "
                              "(gr_poly (pts (xy 0 0) (xy 3 0) (xy 3 0.4) (xy 0 0.4)) (width 0) (fill yes)))"),
                          *stub(12.9, 0.3)], 1),
        "two pads that overlap at the corners": ([pad("A", 10, 0), pad("B", 10.95, 0.95)], 1),
        # The ring of these is not on the inner layers. The hole is.
        "a track at the ring of a via that has no ring": (
            [pad("A", 10, 0), via(10, 0, more=BARE), track(10, 0.22, 20, 0.22, "In1.Cu", 0.1), hole("B", 20, 0)], 2),
        "a track at the hole of a via that has no ring": (
            [pad("A", 10, 0), via(10, 0, more=BARE), track(10, 0.12, 20, 0.12, "In1.Cu", 0.1), hole("B", 20, 0)], 1),
        "a track at the ring of a pad that has no ring": (
            [hole("A", 10, 0, more=BARE), track(10, 0.6, 20, 0.6, "In1.Cu", 0.1), hole("B", 20, 0)], 2),
        "a track at the hole of a pad that has no ring": (
            [hole("A", 10, 0, more=BARE), track(10, 0, 20, 0, "In1.Cu", 0.1), hole("B", 20, 0)], 1),
        "a track at the ring that stays on the outer layer": (
            [hole("A", 10, 0, more=BARE), track(10, 0.6, 20, 0.6, "F.Cu", 0.1), hole("B", 20, 0)], 1),
        "a track at the ring of a large via": (
            [pad("A", 10, 0, size=(0.4, 0.4)), via(10, 0, size=1.2), track(10, 0.5, 20, 0.5, width=0.1), hole("B", 20, 0)], 1),
    },
    "graphics": {
        "a line": ([pad("A", 10, 0), graphic("line", "(start 10 0) (end 20 0)"), pad("B", 20, 0)], 1),
        "a line on a different layer": ([pad("A", 10, 0), graphic("line", "(start 10 0) (end 20 0)", "B.Cu"),
                                         pad("B", 20, 0)], 2),
        "a circle that is not filled": (
            [pad("A", 10, 0), graphic("circle", "(center 12 0) (end 14 0)"), pad("B", 14, 0, size=(0.5, 0.5)),
             pad("C", 12, 0, size=(0.5, 0.5))], 2),
    },
    "zones": {
        "stale fill past the outline": ([pad("A", 10, 0), pad("B", 20, 0),
                                          zone(rect(10, -1, 12, 1), fills=[("F.Cu", AREA)])], 2),
        "a fill": ([pad("A", 10, 0), pad("B", 20, 0), zone(AREA, fills=[("F.Cu", AREA)])], 1),
        "a fill in two parts": (
            [pad("A", 10, 0), pad("B", 20, 0),
             zone(AREA, fills=[("F.Cu", rect(8, -2, 14, 2)), ("F.Cu", rect(16, -2, 22, 2))])], 2),
        "two parts and a track": (
            [pad("A", 10, 0), pad("B", 20, 0), track(13, 0, 17, 0),
             zone(AREA, fills=[("F.Cu", rect(8, -2, 14, 2)), ("F.Cu", rect(16, -2, 22, 2))])], 1),
        "a pad that the fill does not touch": (
            [pad("A", 10, 0), pad("B", 20, 0), pad("C", 15, 0), zone(AREA, fills=[("F.Cu", rect(8, -2, 17, 2))])], 2),
        "a fill on one of two layers": (
            [pad("A", 10, 0), pad("B", 20, 0), pad("C", 10, 0, "B.Cu"), pad("D", 20, 0, "B.Cu"), via(10, 0),
             zone(AREA, "F.Cu B.Cu", [("B.Cu", AREA)])], 2),
        "a fill that touches the corner of a pad": (
            [pad("A", 10, 0), pad("B", 20, 0), zone(AREA, fills=[("F.Cu", rect(10.45, 0.45, 22, 2))])], 1),
        "an arc in a fill": (
            [pad("A", 6, 0), arc(6, 0, 7, 1, 8.5, 0), pad("B", 20, 0), zone(AREA, fills=[("F.Cu", AREA)])], 1),
        # KiCad writes "fill yes" for a zone that it filled. This one has no copper.
        "a fill without copper": ([pad("A", 10, 0), pad("B", 20, 0), zone(AREA, state="yes")], 2),
    },
}


def facts_of(text):
    return bfv.extract_native_board_facts(pcb_text=text, board_name="b")


def plain(facts):
    """The facts without UUIDs, labels and the order of the items. A pad has its reference as its identity."""
    ref = {p["pad_id"]: p["label"] for p in facts["pads"]}
    out = {k: v for k, v in facts.items() if k not in ("non_authoritative_labels", "pad_groups_by_net")}
    out["groups"] = {net: sorted(sorted(ref[i] for i in g) for g in groups)
                     for net, groups in facts["pad_groups_by_net"].items()}
    out["pads"] = [{k: v for k, v in p.items() if k not in ("pad_id", "uuid")} for p in facts["pads"]]
    out["components"] = {k: {**c, "uuid": ""} for k, c in facts["components"].items()}
    for key in ("pads", "copper_items", "zones"):
        out[key] = sorted(json.dumps(i, sort_keys=True) for i in out[key])
    return json.loads(json.dumps(out))


BOARDS = {(point, form): board(form, cases) for point, cases in CASES.items() for form in FORMS}


def corner_board(form, winding):
    """Saved tips at a 2 mm fillet, with and without a separate track."""
    outline = [(6, -4), (10, -4), (10, 0), (15, 0), (15, 4), (6, 4)][::winding]
    cases = {}
    for net, x in (("inside", 0.45), ("outside", 1.5), ("clear", 2.25), ("independent", 1.5)):
        ring = [(8, -0.2), (10, -0.2), (10 + x, -x), (10.2, 0), (10.2, 1), (8, 1)][::winding]
        z = zone(outline, fills=[("F.Cu", ring)], state="yes (smoothing fillet) (radius 2)")
        items = [pad("A", 9, 0.5, size=(0.3, 0.3)), pad("B", 10 + x - 0.08, -x + 0.08, size=(0.16, 0.16)), z]
        if net == "independent":
            items.append(track(9, 0.5, 10 + x - 0.08, -x + 0.08))
        cases[net] = items, 1 if net in ("inside", "independent") else 2
    return board(form, cases)


def kicad(text, refill=False):
    """The open nets of a board in the DRC of KiCad, and the board after KiCad saves it."""
    with tempfile.TemporaryDirectory() as d:
        path, report = os.path.join(d, "b.kicad_pcb"), os.path.join(d, "drc.json")
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        drc = ["drc", "--severity-all", "--format", "json", "-o", report]
        if refill:
            drc.append("--refill-zones")
        for command in (drc, ["upgrade", "--force"]):
            subprocess.run(["kicad-cli", "pcb", *command, path], check=True, capture_output=True)
        with open(report, encoding="utf-8") as f, open(path, encoding="utf-8") as saved:
            return rt.open_nets(json.load(f)["unconnected_items"]), saved.read()


class Connections(unittest.TestCase):
    maxDiff = None

    def check_circle_answers(self, text):
        facts = facts_of(text)
        for i, (net, (_, count)) in enumerate(CASES["circle contacts"].items(), 1):
            question = {"question_id": "circle", "suite": "pcb_qa", "score_dimension": "factual", "expected": {},
                        "query": {"kind": "pads_connected", "net": net, "pad_a": {"label": f"A{i}-1"},
                                  "pad_b": {"label": f"B{i}-1"}}}
            result = bfv.evaluate_question(question, facts)
            with self.subTest(net=net):
                self.assertEqual(len(facts["pad_groups_by_net"][net]), count)
                self.assertEqual(result["actual"]["action"], "answer")
                self.assertEqual(result["actual"]["answer"], {"connected": count == 1})

    def test_circle_answers(self):
        for form in FORMS:
            self.check_circle_answers(BOARDS["circle contacts", form])

    def test_the_connected_pads(self):
        for (point, form), text in BOARDS.items():
            with self.subTest(point=point, form=form):
                found = {net: len(groups) for net, groups in facts_of(text)["pad_groups_by_net"].items()}
                self.assertEqual(found, {net: groups for net, (_, groups) in CASES[point].items()})

    def test_kicad_gives_the_same_open_nets_and_the_same_facts_after_a_save(self):
        if not shutil.which("kicad-cli"):
            self.assertFalse(REQUIRE_LIVE, "KR_REQUIRE_LIVE is set, and there is no kicad-cli")
            self.skipTest("no kicad-cli")
        with ThreadPoolExecutor(4) as pool:
            for ((point, form), text), (found, saved) in zip(BOARDS.items(), pool.map(kicad, BOARDS.values())):
                with self.subTest(point=point, form=form):
                    self.assertEqual(sorted(found), sorted(net for net, (_, n) in CASES[point].items() if n > 1))
                    self.assertEqual(plain(facts_of(saved)), plain(facts_of(text)))
                    if point == "circle contacts":
                        self.check_circle_answers(saved)
                        self.assertEqual(sorted(kicad(saved)[0]), sorted(found))


class Layers(unittest.TestCase):
    def test_the_layers_are_in_the_order_of_the_board(self):
        for form in FORMS:
            with self.subTest(form=form):
                facts = facts_of(BOARDS["layers", form])
                self.assertEqual(facts["copper_stack"], STACK)
                self.assertEqual([i["layers"] for i in facts["copper_items"] if i["kind"] == "via"][:3],
                                 [sorted(STACK), sorted(STACK), ["F.Cu", "In1.Cu"]])

    def test_the_reference_plane_is_on_the_adjacent_layer(self):
        for form in FORMS:
            with self.subTest(form=form):
                facts = facts_of(board(form, {"SIG": ([track(10, 0, 20, 0, "In2.Cu")], 0)}))
                found = bfv.check_reference_plane_coverage(facts, "SIG")
                self.assertEqual(found["checked_ref_layers"], ["In1.Cu", "B.Cu"])


class Footprints(unittest.TestCase):
    def test_a_module_has_the_facts_of_a_footprint(self):
        both = [facts_of(board("KiCad 8", {"SIG": ([pad("A", 10, 0, head=head)], 1)})) for head in ("module", "footprint")]
        self.assertEqual(both[0], both[1])
        self.assertEqual((both[0]["components"]["A1"]["value"], [p["label"] for p in both[0]["pads"]]), ("V", ["A1-1"]))


    def test_the_angle_of_a_footprint_and_the_number_of_a_hole_are_those_that_kicad_writes(self):
        for turn, angle in ((0, 0), (270, -90), (180, 180), (-180, 180), (-90, -90), (540, 180), (12.5, 12.5)):
            facts = facts_of(board("KiCad 8", {"SIG": ([pad("A", 10, 0, turn=turn)], 1)}))
            self.assertEqual(facts["components"]["A1"]["rotation_deg"], angle)
        facts = facts_of(board("KiCad 8", {"SIG": ([hole("A", 10, 0, kind="np_thru_hole")], 1)}))
        self.assertEqual(facts["pads"][0]["pad_number"], "")


class PlainItems(unittest.TestCase):
    """compute_copper_connectivity() without the members that only a board file gives."""

    def test_the_names_give_the_order_of_the_layers(self):
        def item(kind, layers, **more):
            return {"kind": kind, "net": "SIG", "layers": layers, "layer": layers[0], **more}
        at, end = [10000000, 0], [20000000, 0]
        pads = [{"pad_id": i, "x_nm": x, "y_nm": 0, "net": "SIG", "layers": ["F.Cu"], "off_board": i == "off"}
                for i, x in (("a", 10000000), ("b", 20000000), ("off", 10000000))]
        for layer, groups in (("In1.Cu", [["a", "b"]]), ("In2.Cu", [["a"], ["b"]]), ("In10.Cu", [["a"], ["b"]])):
            copper = [item("track", [layer], start=at, end=end), item("via", ["F.Cu", "In1.Cu"], pos=at),
                      item("via", ["F.Cu", "B.Cu"], pos=end), item("track", ["In2.Cu"], start=[0, 0], end=[1, 0]),
                      item("track", ["In10.Cu"], start=[0, 0], end=[1, 0])]
            self.assertEqual(bfv.compute_copper_connectivity(pads, copper), {"SIG": groups})


class LayerNames(unittest.TestCase):
    def test_the_name_of_the_two_outer_layers(self):
        for form in FORMS:
            facts = facts_of(BOARDS["F&B.Cu", form])
            # KiCad saves F&B.Cu of a pad as *.Cu.
            self.assertEqual([p["layers"] for p in facts["pads"] if p["ref"] in ("A1", "A4")], [sorted(STACK)] * 2)
            self.assertEqual([z["layer"] for z in facts["zones"]], ["B.Cu", "F.Cu"])


class Zones(unittest.TestCase):
    def test_entire_fillet_span(self):
        for form in FORMS:
            for winding in (1, -1):
                text = corner_board(form, winding)
                with self.subTest(form=form, winding=winding):
                    self.check_corner_answers(text)

    def check_corner_answers(self, text):
        facts = facts_of(text)
        self.assertEqual(facts["zone_refill_nets"], ["clear", "independent", "outside"])
        for i, net in enumerate(("inside", "outside", "clear", "independent"), 1):
            query = {"kind": "pads_connected", "net": net, "pad_a": {"label": f"A{i}-1"},
                     "pad_b": {"label": f"B{i}-1"}}
            question = {"question_id": "corner", "suite": "pcb_qa", "score_dimension": "factual",
                        "expected": {}, "query": query}
            result = bfv.evaluate_question(question, facts)
            groups = facts["pad_groups_by_net"][net]
            if net in ("outside", "clear"):
                self.assertEqual(len(groups), 2)
                self.assertEqual(result["actual"]["action"], "refuse")
                self.assertEqual(result["actual"]["refusal_reason"], "zone_refill_required")
                self.assertIsNone(result["native_witness"]["connected"])
            else:
                self.assertEqual(len(groups), 1)
                self.assertEqual(result["actual"]["answer"], {"connected": True})

    @unittest.skipUnless(shutil.which("kicad-cli") or REQUIRE_LIVE, "no kicad-cli")
    def test_kicad_keeps_the_saved_tip_until_refill(self):
        for form in FORMS:
            for winding in (1, -1):
                with self.subTest(form=form, winding=winding):
                    text = corner_board(form, winding)
                    opens, saved = kicad(text)
                    self.assertFalse(opens)
                    self.assertFalse(kicad(saved)[0])
                    self.check_corner_answers(saved)
                    # The 0.45 mm tip is inside the triangle but a real refill also removes it.
                    self.assertEqual(kicad(text, refill=True)[0], {"inside": 1, "outside": 1, "clear": 1})

    def test_gaps_between_boundary_allowances(self):
        # Both endpoints and the midpoint of the top side lie in the two
        # fillet triangles. The segment between them still crosses a gap.
        notch = [(0, 0), (100, 0), (100, 100), (240, 100), (240, 0), (340, 0), (340, 200), (0, 200)]
        self.assertFalse(bfv._fill_inside(rect(101, 90, 191, 120), notch, [], 57))
        self.assertTrue(bfv._fill_inside(rect(101, 90, 191, 120), notch, [], 97))
        # Two 3 nm sloping edge bands meet at y=96, but leave a gap at y=95.
        vee = [(0, 0), (10, 0), (110, 100), (210, 0), (220, 0), (220, 110), (0, 110)]
        self.assertFalse(bfv._fill_inside(rect(105, 95, 112, 104), vee, []))
        self.assertTrue(bfv._fill_inside(rect(105, 96, 112, 104), vee, []))

    def test_arc_allowance_has_inner_and_angular_limits(self):
        notch = [(0, 0), (10000, 0), (10000, 20000), (50000, 20000),
                 (50000, 0), (60000, 0), (60000, 30000), (0, 30000)]
        circle = bfv.ns._Arc((39000, 19000), (21000, 19000), (39000, 19000), 0)
        self.assertFalse(bfv._fill_inside(rect(16100, 19000, 34500, 25000), notch, [], arcs=[circle]))
        self.assertTrue(bfv._fill_inside(rect(16100, 19000, 25000, 25000), notch, [], arcs=[circle]))
        arc = bfv.ns._Arc((39900, 10000), (20100, 11000), (39900, 12000), 0)
        self.assertFalse(bfv._fill_inside(rect(39000, 2000, 40000, 14000), notch, [], arcs=[arc]))
        self.assertTrue(bfv._fill_inside(rect(39000, 2000, 40000, 9000), notch, [], arcs=[arc]))

    def test_tangent_limit_and_cutout(self):
        notch = [(0, 0), (1000000, 0), (1000000, 500000), (2000000, 500000),
                 (2000000, 1000000), (0, 1000000)]
        for direction in (1, -1):
            for extra in (3, 4):
                x = 1125000 + extra
                ring = [(x - 2, 499998), (x - 1, 499999), (x + 1000, 505000), (x - 1000, 505000)]
                for gap in (1, -1):
                    hole = rect(x - 10, 505000 + gap, x + 10, 505010)
                    self.assertEqual(bfv._fill_inside(ring, notch[::direction], [hole], 125000),
                                     extra == 3 and gap == 1)

    def test_stale_islands_need_a_refill(self):
        question = {"question_id": "stale", "suite": "pcb_qa", "score_dimension": "factual", "expected": {},
                    "query": {"kind": "pads_connected", "net": "SIG", "pad_a": {"label": "A1-1"},
                              "pad_b": {"label": "B1-1"}}}
        for form in FORMS:
            for outline, hole in ((rect(10, -1, 12, 1), None), (AREA, rect(19, -1, 21, 1)),
                                  (AREA, rect(14, -3, 16, 3))):
                def stale(row, num, name):
                    z = zone(outline, fills=[("F.Cu", AREA)])(row, num, name)
                    if hole:
                        cut = "(polygon (pts " + " ".join(f"(xy {x} {row+y})" for x, y in hole) + "))"
                        z = z.replace("(filled_polygon", cut + " (filled_polygon")
                    return z

                with self.subTest(form=form, outline=outline, hole=hole):
                    items = [pad("A", 10, 0), pad("B", 20, 0), stale]
                    facts = facts_of(board(form, {"SIG": (items, 2)}))
                    self.assertEqual(facts["zone_refill_nets"], ["SIG"])
                    self.assertEqual(facts["zone_outline_nets"], [])
                    self.assertEqual(len(facts["pad_groups_by_net"]["SIG"]), 2)
                    result = bfv.evaluate_question(question, facts)
                    self.assertEqual(result["actual"]["refusal_reason"], "zone_refill_required")
                    self.assertEqual(result["native_witness"]["zone_geometry"], "refill_required")
                    self.assertIsNone(result["native_witness"]["connected"])

    def test_good_fill_survives_on_a_different_layer(self):
        for form in FORMS:
            items = [pad("A", 10, 0), pad("B", 20, 0), pad("C", 10, 0, "B.Cu"), pad("D", 20, 0, "B.Cu"),
                     zone(AREA, "F.Cu B.Cu", [("F.Cu", rect(7, -2, 22, 2)), ("B.Cu", AREA)])]
            facts = facts_of(board(form, {"SIG": (items, 3)}))
            self.assertEqual(facts["zone_refill_nets"], ["SIG"])
            self.assertEqual(plain(facts)["groups"]["SIG"], [["A1-1"], ["B1-1"], ["C1-1", "D1-1"]])

    def test_saved_fillet_and_integer_intersection(self):
        # A fillet at a concave corner adds copper beyond the straight sides.
        notch = [(0, 0), (1000000, 0), (1000000, 500000), (2000000, 500000),
                 (2000000, 1000000), (0, 1000000)]
        island = [(900000, 400000), (1029000, 471000), (1100000, 500000), (900000, 600000)]
        self.assertFalse(bfv._fill_inside(island, notch, []))
        self.assertTrue(bfv._fill_inside(island, notch, [], 125000))
        self.assertFalse(bfv._fill_inside(island, notch, [], 10000))
        triangle = [(0, 0), (1000000, 1000000), (0, 1000000)]
        self.assertTrue(bfv._fill_inside(rect(0, 499998, 500000, 800000), triangle, []))
        self.assertFalse(bfv._fill_inside(rect(0, 499000, 500000, 800000), triangle, []))

    def test_acute_fillet_tangent(self):
        # At the VIN_RAW corner of the DDR4 tester the 0.50 mm fillet
        # starts 0.50662 mm from the corner, 1 nm past the straight edge.
        outline = [(0, 3800000), (5500000, 3800000), (5450000, 0),
                   (12000000, 0), (12000000, 5600000), (0, 5600000)]
        island = [(4900000, 4300000), (4993382, 3800000), (4993382, 3799999),
                  (5047855, 3792767), (5500000, 4100000)]
        for boundary in (outline, outline[::-1]):
            self.assertTrue(bfv._fill_inside(island, boundary, [], 500000))
            self.assertFalse(bfv._fill_inside(island, boundary, [], 490000))

    def test_rounded_tangent_at_an_obtuse_fillet(self):
        # A saved 0.125 mm fillet on a 135 degree corner of the LPDDR4 board.
        # The first point is 51,778 nm along the edge. The tangent is at 51,776.7.
        outline = [(6000000, 2000000), (400000, 2000000), (400000, 1250000),
                   (0, 850000), (0, 0), (6000000, 0)]
        ring = [(400000, 1301778), (399999, 1301773), (390485, 1253941),
                (363388, 1213388), (900000, 1200000), (900000, 1600000)]
        self.assertTrue(bfv._fill_inside(ring, outline, [], 125000))
        self.assertFalse(bfv._fill_inside(ring, outline, [], 124000))

    def test_saved_points_between_arc_chords(self):
        # A point on a 1 mm arc can lie outside the chord used by the reader.
        arc = "(arc (start 15 9) (mid 15.707107 9.292893) (end 16 10))"
        for form in FORMS:
            for x, suspect in ((15.087156, []), (15.5, ["SIG"])):
                ring = [(11, 0), (x, -0.996195), (15.5, 0), (11, 1)]
                z = zone(rect(10, -1, 16, 2), fills=[("F.Cu", ring)])
                text = board(form, {"SIG": ([z], 0)}).replace("(xy 16 9)", arc)
                self.assertEqual(facts_of(text)["zone_refill_nets"], suspect)

    def test_nonrectangular_fill_boundaries(self):
        # All four corners are inside, but the top edge crosses a notch.
        outline = [(0, 0), (4, 0), (4, 5), (6, 5), (6, 0), (10, 0), (10, 10), (0, 10)]
        self.assertFalse(bfv._fill_inside(rect(1, 1, 9, 9), outline, []))
        hole = rect(1, 6, 9, 9)
        self.assertFalse(bfv._fill_inside(hole, outline, [hole]))
        self.assertTrue(bfv._fill_inside(rect(0, 6, 1, 9), outline, [hole]))
        self.assertTrue(bfv._fill_inside(rect(1, 6, 9, 9), outline, []))
        self.assertTrue(bfv._fill_inside(rect(1, 6, 9, 9), outline, [rect(2, 2, 3, 4)]))

    def test_the_result_tells_when_a_connection_uses_the_outline_of_a_zone(self):
        def question(net):
            return {"question_id": "q", "suite": "pcb_qa", "score_dimension": "factual", "expected": {}, "query": {
                "kind": "pads_connected", "net": net, "pad_a": {"label": "A1-1"}, "pad_b": {"label": "B1-1"}}}
        items = [pad("A", 10, 0), pad("B", 20, 0)]
        for more, nets, geometry, groups in (
                (lambda *a: zone(rect(18, -2, 22, 2))(*a) + graphic("line", "(start 10 0) (end 18.5 1)")(*a), ["SIG"],
                 "outline", 1),
                (zone(AREA), ["SIG"], "outline", 1), (zone(AREA, "B.Cu"), ["SIG"], "outline", 2), (zone(AREA, fills=[("F.Cu", AREA)]), [], "fill", 1),
                (track(10, 0, 20, 0), [], None, 1),
                (lambda row, num, name: zone(AREA, "B.Cu")(row, 0, ""), [], None, 2),
                # Only the middle of this arc is in the outline.
                (lambda *a: zone(rect(12, -2, 22, 2))(*a) + arc(10, 0, 13, 1.5, 10, 1.5)(*a), ["SIG"], "outline", 1),
                # KiCad 5 writes no layer in a fill.
                (lambda *a: zone(AREA, fills=[("F.Cu", AREA)])(*a).replace('(filled_polygon (layer "F.Cu")', "(filled_polygon"),
                 [], "fill", 1)):
            facts = facts_of(board("KiCad 9", {"SIG": ([*items, more], 1)}))
            self.assertEqual((facts["zone_outline_nets"], len(facts["pad_groups_by_net"]["SIG"])), (nets, groups))
            witness = bfv.evaluate_question(question("SIG"), facts)["native_witness"]
            self.assertEqual(witness["zone_geometry"], geometry)

    def test_a_rule_area_is_not_a_zone_without_a_fill(self):
        area = zone(AREA, more="(keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour not_allowed) "
                               "(footprints allowed))")
        facts = facts_of(board("KiCad 9", {"SIG": ([pad("A", 10, 0), pad("B", 20, 0), area], 2)}))
        self.assertEqual((facts["zone_outline_nets"], len(facts["pad_groups_by_net"]["SIG"])), ([], 2))

    def test_the_reference_plane_uses_the_outline(self):
        facts = facts_of(board("KiCad 9", {"SIG": ([track(10, 0, 20, 0), zone(AREA, "In1.Cu", [("In1.Cu", AREA)])], 0)}))
        found = bfv.check_reference_plane_coverage(facts, "SIG", expected_ref_net="SIG")
        self.assertEqual((found["covered"], found["zone_geometry"]), (True, "outline"))
        found = bfv.check_reference_plane_coverage(facts, "SIG", expected_ref_net="GND")
        self.assertEqual((found["covered"], found["zone_geometry"]), (False, "outline"))


class Arcs(unittest.TestCase):
    def test_an_arc_is_a_track_with_a_middle_point(self):
        facts = facts_of(board("KiCad 9", {"SIG": ([arc(15, 0, 17, 2, 19, 0)], 0)}))
        no_middle = arc(15, 0, 17, 2, 19, 0)(10, 1, "SIG").replace("(mid 17 12)", "")
        self.assertNotIn("mid", no_middle)
        text = board("KiCad 9", {"SIG": ([lambda *a: no_middle], 0)})
        self.assertEqual(facts_of(text)["copper_items"], [])
        self.assertEqual(facts["copper_items"], [
            {"kind": "track", "net": "SIG", "layer": "F.Cu", "width": 250000, "start": [15000000, 10000000],
             "mid": [17000000, 12000000], "end": [19000000, 10000000]}])

    def test_the_reference_plane_is_checked_along_the_arc(self):
        def plane(x0, y0, x1, y1):
            return lambda row, num, name: (
                '(zone (net 0) (net_name "") (layer "In1.Cu") (hatch edge 0.5) (polygon (pts (xy %s %s) (xy %s %s) '
                '(xy %s %s) (xy %s %s))))' % (x0, row + y0, x1, row + y0, x1, row + y1, x0, row + y1))
        for y1, covered in ((3, True), (1, False)):
            facts = facts_of(board("KiCad 9", {"SIG": ([arc(15, 0, 17, 2, 19, 0), plane(10, -1, 25, y1)], 0)}))
            found = bfv.check_reference_plane_coverage(facts, "SIG", expected_ref_layer="In1.Cu", expected_ref_net=None)
            self.assertEqual(found["covered"], covered, found)


if __name__ == "__main__":
    unittest.main()
