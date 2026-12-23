#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 377: the Python readers of the board outline and round corners, arcs in polygons and curves."""
import contextlib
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
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))

import heldout_corpus as hc  # noqa: E402
import kicad_noswig as ns  # noqa: E402
import placement_eval as pe  # noqa: E402
import visual_report as vr  # noqa: E402

ROUTER = os.environ.get("KR_ROUTER", "")
KINDS = ("arc", "rect", "polyarc", "curve")
# A drawing on the board, or in a footprint at (20, 10) with this angle.
FRAMES = (None, 0, 90, 180, 30)
EDGE = '(stroke (width 0.05) (type solid)) (fill no) (layer "Edge.Cuts"))'
BROKEN = (
    '(gr_arc (start 5 5) (end 8 8) (layer "Edge.Cuts"))',
    '(gr_curve (pts (xy 5 5) (xy 6 5) (xy 7 6)) (layer "Edge.Cuts"))',
    '(gr_poly (pts (xy 5 5) (xy 6 5)) (layer "Edge.Cuts"))',
    '(gr_rect (start 5 5) (layer "Edge.Cuts"))',
    # An item in a polygon that is not a point, and an arc without `mid`.
    '(gr_poly (pts (xy 5 5) (xy 9 5) (bow (start 9 5) (end 9 9)) (xy 9 9) (xy 5 9)) (layer "Edge.Cuts"))',
    '(gr_poly (pts (xy 5 5) (xy 9 5) (arc (start 9 5) (end 9 9)) (xy 5 9)) (layer "Edge.Cuts"))',
    # The direction of a full circle in a polygon is not known.
    '(gr_poly (pts (xy 5 5) (xy 9 5) (arc (start 9 9) (mid 12 9) (end 9 9)) (xy 5 9)) (layer "Edge.Cuts"))',
    # No circle goes through these points.
    '(gr_arc (start 5 5) (mid 5 5) (end 5 5) (layer "Edge.Cuts"))',
    '(gr_arc (start 5 5) (mid 9 5) (end 9 5) (layer "Edge.Cuts"))',
    '(gr_arc (start 5 5) (mid 1 5) (end 5.000001 5) (layer "Edge.Cuts"))',
)


def turn(x, y, deg):
    c, s = math.cos(math.radians(deg)), math.sin(math.radians(deg))
    return x * c + y * s, -x * s + y * c


def draw(kind, angle, x0, y0, x1, y1, r):
    """A rectangle with round corners at this board position. A `rect` turns with its footprint."""
    head = "(gr_" if angle is None else "(fp_"

    def at(x, y):
        if angle is not None:
            x, y = turn(x - 20, y - 10, 0 if kind == "rect" and angle % 90 else -angle)
        return f"{x:.6f} {y:.6f}"

    d = r * (1 - math.sqrt(0.5))
    corners = [((x0, y0 + r), (x0 + d, y0 + d), (x0 + r, y0), (x0, y0)),
               ((x1 - r, y0), (x1 - d, y0 + d), (x1, y0 + r), (x1, y0)),
               ((x1, y1 - r), (x1 - d, y1 - d), (x1 - r, y1), (x1, y1)),
               ((x0 + r, y1), (x0 + d, y1 - d), (x0, y1 - r), (x0, y1))]
    if kind == "fullarc":  # one arc with equal ends, as KiCad writes a full circle
        body = f"{head}arc (start {at(x1, y0 + r)}) (mid {at(x0, y0 + r)}) (end {at(x1, y0 + r)}) {EDGE}"
    elif kind == "rect":
        body = f"{head}rect (start {at(x0, y0)}) (end {at(x1, y1)}) (radius {r}) {EDGE}"
    elif kind == "polyarc":
        body = head + "poly (pts " + " ".join(
            f"(arc (start {at(*a)}) (mid {at(*m)}) (end {at(*b)}))" for a, m, b, _ in corners) + f") {EDGE}"
    else:
        body = ""
        for i, (a, m, b, c) in enumerate(corners):
            n = corners[(i + 1) % 4][0]
            if math.dist(b, n) > 1e-6:
                body += f"{head}line (start {at(*b)}) (end {at(*n)}) {EDGE}"
            if kind == "arc":
                body += f"{head}arc (start {at(*a)}) (mid {at(*m)}) (end {at(*b)}) {EDGE}"
            else:  # a curve that is at most 0.03% of the radius from the arc
                p, q = ([v[k] + 0.5522847498 * (c[k] - v[k]) for k in (0, 1)] for v in (a, b))
                body += f"{head}curve (pts " + " ".join(f"(xy {at(*v)})" for v in (a, p, q, b)) + f") {EDGE}"
    if angle is None:
        return body
    return ('(footprint "T:EDGE" (layer "F.Cu") (uuid "e0000000-0000-4000-8000-000000000000") '
            f'(at 20 10 {angle}) (property "Reference" "H9" (at 0 0 0) (layer "F.SilkS")) (locked yes) (attr board_only) {body})')


def distance(p, angle, x0, y0, x1, y1, r):
    """The distance in mm from the edge of the true shape. It is negative inside."""
    x, y = p
    if angle is not None and angle % 90:
        x, y = turn(x - 20, y - 10, -angle)
        x, y = x + 20, y + 10
    qx, qy = abs(x - (x0 + x1) / 2) - (x1 - x0) / 2 + r, abs(y - (y0 + y1) / 2) - (y1 - y0) / 2 + r
    return math.hypot(max(qx, 0), max(qy, 0)) + min(max(qx, qy), 0) - r


def ring_error(ring, *shape):
    """The largest distance of the corners and of the chord middles of a ring from the true edge."""
    pairs = list(zip(ring, ring[1:] + ring[:1]))
    return max(abs(distance(((a[0] + b[0]) / 2, (a[1] + b[1]) / 2), *shape)) for a, b in pairs + [(p, p) for p in ring])


def area(ring):
    return abs(sum(a[0] * b[1] - a[1] * b[0] for a, b in zip(ring, ring[1:] + ring[:1]))) / 2


def pad(ref, x, y, net):
    n = int.from_bytes(ref.encode(), "big")
    return (f'(footprint "T:{ref}" (layer "F.Cu") (uuid "{n:08d}-0000-4000-8000-000000000000") (at {x} {y}) '
            f'(property "Reference" "{ref}" (at 0 0 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15)))) '
            f'(pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net "{net}") (uuid "{n:08d}-0000-4000-8000-000000000001")))')


def board(body):
    return ('(kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0") (general (thickness 1.6)) (paper "A4") '
            '(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (5 "F.SilkS" user) (25 "Edge.Cuts" user)) '
            f'(setup (pad_to_mask_clearance 0)) {body})')


def dsn_rings(text):
    """The boundary and the holes of a DSN file, in mm with +Y down."""
    numbers = r"\s+([-\d.\s]+)\)"
    out = []
    for pattern in (r"\(boundary\s*\(path pcb 0" + numbers, r'\(keepout "[^"]*" \(polygon signal 0' + numbers):
        out.append([])
        for m in re.finditer(pattern, text):
            v = [float(x) / 1000 for x in m.group(1).split()]
            ring = [(x, -y) for x, y in zip(v[::2], v[1::2])]
            out[-1].append(ring[:-1] if ring[0] == ring[-1] else ring)
    return out


def read_all(text):
    """The rings (outline, holes) in mm that each Python reader gives, and the text on stderr."""
    err = io.StringIO()
    with contextlib.redirect_stderr(err), tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "b.kicad_pcb")
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        outer, holes = dsn_rings(ns.export_dsn_text(text, "b"))
        report = vr.parse_kicad_pcb_file(path)
        placement = pe.parse_kicad_pcb(text)
        corpus = hc.extract_board_geometry(text)
    return outer, holes, report, placement, corpus, err.getvalue()


def cases(radii=(3.0,)):
    for angle in FRAMES:
        for kind in KINDS:
            for r in radii:
                yield kind, angle, r
        yield "fullarc", angle, 5.0


class OutlineReaders(unittest.TestCase):
    def test_each_shape_as_outline_and_as_cutout(self):
        for kind, angle, r in cases((0.05, 3.0, 5.0)):
            x1 = 20 if kind == "fullarc" else 26
            shape = (angle if kind == "rect" else None, 10, 5, x1, 15, r)
            text = draw(kind, angle, *shape[1:])
            limit = 0.0052 + (0.0003 * r if kind == "curve" else 0)
            with self.subTest(kind=kind, angle=angle, radius=r):
                outer, holes, report, placement, corpus, err = read_all(board(text))
                self.assertEqual((len(outer), len(holes), err, report.outline_warning), (1, 0, "", ""))
                self.assertLess(ring_error(outer[0], *shape), limit)
                points = [p for path in report.outline_paths for p in path] or [
                    (x + q * math.cos(k), y + q * math.sin(k)) for x, y, q in report.outline_circles for k in range(6)]
                # visual_report draws an arc with its own number of chords, so only the points are exact.
                self.assertLess(max(abs(distance(p, *shape)) for p in points), limit)
                self.assertLess(max(abs(distance(p, *shape)) for p in placement.outline_pts), limit)
                # placement_eval has 8 chords for an arc, and it joins open lines with a tolerance of 0.05 mm.
                if kind not in ("arc", "fullarc") and (kind != "curve" or r > 0.05):
                    self.assertLess(ring_error(placement.outline_pts, *shape), limit)
                true_area = 10 * (x1 - 10) - (4 - math.pi) * r * r
                self.assertAlmostEqual(area(outer[0]), true_area, delta=0.2)
                box = [10.0, x1 - 10.0]
                if kind == "rect" and angle == 30:  # each side has the centers of two corners and two radii
                    c, s = math.cos(math.radians(30)), 0.5
                    box = [(16 - 2 * r) * s + (10 - 2 * r) * c + 2 * r, (16 - 2 * r) * c + (10 - 2 * r) * s + 2 * r]
                if kind == "rect" or angle is None or angle % 90 == 0:
                    for a, b in zip(corpus["outline_mm"], box):
                        self.assertAlmostEqual(a, b, delta=0.011)

                outer, holes, report, placement, _, err = read_all(board('(gr_rect (start 0 0) (end 40 30) ' + EDGE + text))
                self.assertEqual((len(outer), len(holes), err), (1, 1, ""))
                self.assertEqual(area(outer[0]), 1200.0)
                self.assertLess(ring_error(holes[0], *shape), limit)
                self.assertAlmostEqual(area(holes[0]), true_area, delta=0.2)
                self.assertEqual(area(placement.outline_pts), 1200.0)
                inner = [e for e in placement.outline_edges if 0 < e[0][0] < 40 and 0 < e[0][1] < 30]
                self.assertLess(max(abs(distance(a, *shape)) for a, _ in inner), limit)

    def test_the_radius_has_the_limit_of_kicad(self):
        for text, r in (("", 0.0), ("(radius 0)", 0.0), ("(radius -1)", 0.0), ("(radius 99)", 5.0)):
            with self.subTest(text):
                outer = read_all(board(f"(gr_rect (start 10 5) (end 26 15) {text} {EDGE}"))[0]
                self.assertLess(ring_error(outer[0], None, 10, 5, 26, 15, r), 0.0052)
                self.assertEqual(len(outer[0]) == 4, r == 0)

    def test_a_curve_can_go_outside_the_box_of_its_ends(self):
        text = board("(gr_curve (pts (xy 0 0) (xy -5 -20) (xy 15 -20) (xy 10 0)) " + EDGE
                     + "".join(f"(gr_line (start {a}) (end {b}) {EDGE}" for a, b in
                               (("10 0", "10 10"), ("10 10", "0 10"), ("0 10", "0 0"))))
        outer, _, report, placement, corpus, _ = read_all(text)
        for ring in (outer[0], placement.outline_pts, [p for path in report.outline_paths for p in path]):
            self.assertAlmostEqual(min(y for _, y in ring), -15.0, delta=0.005)
        self.assertAlmostEqual(max(corpus["outline_mm"]), 25.0, delta=0.006)
        self.assertEqual(ns.curve_points((0, 0), (1, 0), (2, 0), (3, 0), 0.005), [(0, 0), (3, 0)])

    def test_a_large_circle_keeps_the_error_limit(self):
        # The limit of 128 chords gave an error of 30 um for this radius.
        outer = read_all(board("(gr_circle (center 0 0) (end 100 0) " + EDGE))[0]
        r = [math.hypot((a[0] + b[0]) / 2, (a[1] + b[1]) / 2) for a, b in zip(outer[0], outer[0][1:] + outer[0][:1])]
        self.assertGreater(min(r), 100 - 0.0052)
        self.assertLess(max(math.hypot(*p) for p in outer[0]), 100.0001)

    def test_a_shape_that_the_reader_cannot_use_gives_a_message(self):
        square = "(gr_rect (start 0 0) (end 40 30) " + EDGE
        for shape in BROKEN:
            with self.subTest(shape):
                _, _, report, _, _, err = read_all(board(square + shape))
                message = (f"1 shape(s) on Edge.Cuts cannot be read ({shape[1:].split()[0]}). "
                           "The board edge is not complete.")
                # heldout_corpus uses the points of the other shapes for its box. visual_report has its own text.
                self.assertEqual(err.count(f"warning: outline_shape_skipped: {message}\n"), 3 if "gr_curve" in shape else 2)
                self.assertEqual(report.outline_warning, message)
                html, summary = self.render(board(square + shape))
                self.assertIn(f'<p class="outline-warning">{message}</p>', html)
                self.assertEqual(summary["outline_warning"], message)
        for shape in ('(gr_text "EDGE" (at 5 5) (layer "Edge.Cuts"))', '(gr_line (start 5 5) (end 5 5) (layer "Edge.Cuts"))',
                      '(gr_curve (pts (xy 5 5)) (layer "F.SilkS"))',
                      # A polygon can have an arc of some nanometers after rounding.
                      '(gr_poly (pts (xy 5 5) (arc (start 9 5) (mid 9 5) (end 9.000002 5)) (xy 9 9)) (layer "Edge.Cuts"))'):
            with self.subTest(shape):
                _, _, report, _, _, err = read_all(board(square + shape))
                self.assertEqual((err, report.outline_warning), ("", ""))
        html, summary = self.render(board(square))
        self.assertNotIn("outline-warning", html)
        self.assertNotIn("outline_warning", summary)

    def render(self, text):
        with tempfile.TemporaryDirectory() as tmp:
            paths = [os.path.join(tmp, n) for n in ("b.kicad_pcb", "b.html", "b.json")]
            with open(paths[0], "w", encoding="utf-8") as f:
                f.write(text)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(vr.main(["--pcb", paths[0], "--out", paths[1], "--json-summary", paths[2]]), 0)
            with open(paths[1], encoding="utf-8") as h, open(paths[2], encoding="utf-8") as j:
                return h.read(), json.load(j)


def _have_kicad():
    return importlib.util.find_spec("pcbnew") is not None and shutil.which("kicad-cli") is not None


def gap(ring, other):
    """The largest distance from a point of one ring to the other ring, in both directions."""
    def one(r, s):
        worst = 0.0
        for a, b in zip(r, r[1:] + r[:1]):
            for k in range(4):
                p = (a[0] + (b[0] - a[0]) * k / 4, a[1] + (b[1] - a[1]) * k / 4)
                best = 1e9
                for c, d in zip(s, s[1:] + s[:1]):
                    dx, dy = d[0] - c[0], d[1] - c[1]
                    n = dx * dx + dy * dy
                    t = max(0.0, min(1.0, ((p[0] - c[0]) * dx + (p[1] - c[1]) * dy) / n)) if n else 0.0
                    best = min(best, math.hypot(p[0] - c[0] - t * dx, p[1] - c[1] - t * dy))
                worst = max(worst, best)
        return worst
    return max(one(ring, other), one(other, ring))


@unittest.skipUnless(_have_kicad() or os.environ.get("KR_REQUIRE_LIVE") == "1", "KiCad not available")
class OutlineReadersLive(unittest.TestCase):
    """The same shapes in KiCad 10."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = tmp.name

    def write(self, name, text):
        path = os.path.join(self.tmp, name)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        return path

    def test_the_boundary_and_the_holes_match_kicad(self):
        import pcbnew
        for kind, angle, r in cases():
            text = draw(kind, angle, 10, 5, 20 if kind == "fullarc" else 26, 15, r)
            for hole in (False, True):
                with self.subTest(kind=kind, angle=angle, hole=hole):
                    source = board(("(gr_rect (start 0 0) (end 40 30) " + EDGE if hole else "") + text)
                    path = self.write("b.kicad_pcb", source)
                    dsn = os.path.join(self.tmp, "b.dsn")
                    self.assertTrue(pcbnew.ExportSpecctraDSN(pcbnew.LoadBoard(path), dsn))
                    with open(dsn, encoding="utf-8") as f:
                        theirs = dsn_rings(f.read())
                    ours = dsn_rings(ns.export_dsn_text(source, "b"))
                    self.assertEqual([len(rings) for rings in ours], [len(rings) for rings in theirs])
                    # Each side has an error of at most 5 um.
                    for a, b in zip(ours[0] + ours[1], theirs[0] + theirs[1]):
                        self.assertLess(gap(a, b), 0.0101)

    @unittest.skipUnless(ROUTER or os.environ.get("KR_REQUIRE_LIVE") == "1", "KR_ROUTER not set")
    def test_a_route_near_a_cut_corner_has_no_edge_violation(self):
        rules = {"board": {"design_settings": {"rules": {"min_clearance": 0.15, "min_copper_edge_clearance": 0.5}}},
                 "net_settings": {"classes": [{"name": "Default", "clearance": 0.15, "track_width": 0.2,
                                               "via_diameter": 0.6, "via_drill": 0.3}]}}
        wall = ('(zone (net 0) (net_name "") (layers "F.Cu" "B.Cu") (uuid "b0000000-0000-4000-8000-000000000000") (hatch edge 0.5) '
                '(connect_pads (clearance 0)) (min_thickness 0.25) (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) '
                '(copperpour allowed) (footprints allowed)) (fill (thermal_gap 0.5) (thermal_bridge_width 0.5)) '
                '(polygon (pts (xy 23 2.6) (xy 25.5 2.6) (xy 25.5 12) (xy 23 12))))')
        boards = {}
        for kind in (*KINDS, "fullarc"):
            # The short way goes through the corner that is cut off, or through the cutout.
            if kind != "fullarc":
                boards[kind, None, "corner"] = (draw(kind, None, 1, 1, 29, 15, 7) + pad("U1", 20, 4, "A")
                                                + pad("J1", 27, 6, "A") + wall)
            boards[kind, 90, "hole"] = ("(gr_rect (start 0 0) (end 30 20) " + EDGE + draw(kind, 90, 12, 6, 18, 12, 3)
                                        + pad("U1", 5, 9, "A") + pad("J1", 25, 9, "A"))

        def route(item):
            (kind, angle, name), body = item
            source, stem = board(body), f"{kind}-{angle}-{name}"
            path = self.write(stem + ".kicad_pcb", source)
            self.write(stem + ".kicad_pro", json.dumps(rules))
            dsn = self.write(stem + ".dsn", ns.export_dsn_text(source, stem, board_path=path))
            ses, report = (os.path.join(self.tmp, stem + end) for end in (".ses", ".json"))
            subprocess.run([ROUTER, "--input", dsn, "--output", ses, "--threads", "1"], check=True, capture_output=True)
            with open(ses, encoding="utf-8") as f:
                routed = ns.import_ses_text(source, f.read(), board_path=path)
            self.write(stem + ".kicad_pcb", routed)
            subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json", "-o", report, path], check=True, capture_output=True)
            with open(report, encoding="utf-8") as f:
                return json.load(f)

        with ThreadPoolExecutor(4) as pool:
            for case, drc in zip(boards, pool.map(route, boards.items())):
                with self.subTest(case):
                    self.assertEqual(drc["unconnected_items"], [])
                    self.assertNotIn("copper_edge_clearance", [v["type"] for v in drc["violations"]])


if __name__ == "__main__":
    unittest.main()
