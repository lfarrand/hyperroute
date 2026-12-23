#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 326: the cutouts of a KiCad zone.

The offline tests check the zone reader and the DSN of tools/kicad_noswig.py. The live tests (mandatory
when KR_REQUIRE_LIVE=1) compare the readers with KiCad 10: DRC, zone fill and pcbnew's Specctra export.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.normpath(os.path.join(HERE, "..", "..", "tools")))

import kicad_noswig as ns  # noqa: E402

try:
    import pcbnew
except Exception:  # noqa: BLE001
    pcbnew = None

KICAD_CLI = shutil.which("kicad-cli")
ROUTER = os.environ.get("KR_ROUTER", "")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"
LIVE = pcbnew is not None and KICAD_CLI is not None and os.path.exists(ROUTER)

RULES = ("tracks", "vias", "pads", "copperpour", "footprints")


def rect(x0, y0, x1, y1):
    return [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]


OUTER = rect(10, 10, 40, 40)
CUTOUT = rect(18, 18, 32, 32)
# name: the polygons of one zone
CASES = {
    "no cutout": [OUTER],
    "one": [OUTER, CUTOUT],
    "one, other direction": [OUTER, CUTOUT[::-1]],
    "two": [OUTER, rect(13, 15, 22, 35), rect(28, 15, 37, 35)],
    "polygon in the cutout": [OUTER, rect(15, 15, 35, 35), rect(21, 21, 29, 29)],
    "polygon outside": [rect(10, 10, 22, 40), rect(28, 10, 40, 40)],
    "across the outline": [OUTER, rect(30, 20, 46, 30)],
    "overlap": [OUTER, rect(14, 14, 28, 28), rect(22, 22, 36, 36)],
    "equal to the outline": [OUTER, OUTER],
    "two points": [OUTER, [(18, 18), (32, 32)]],
    "one point": [OUTER, [(18, 18)]],
    "empty": [OUTER, []],
    "on one line": [OUTER, [(18, 18), (25, 25), (32, 32)]],
    "empty first": [[], OUTER, CUTOUT],
    "two points first": [[(10, 10), (40, 40)], CUTOUT],
}


def polygons_text(polys):
    return " ".join("(polygon (pts %s))" % " ".join("(xy %s %s)" % p for p in poly) for poly in polys)


def uid(n):
    return "00000000-0000-4000-8000-%012x" % n


def keepout(polys, forbid=RULES, layers='(layer "F.Cu")', n=1):
    rules = " ".join("(%s %s)" % (r, "not_allowed" if r in forbid else "allowed") for r in RULES)
    return ('(zone %s (uuid "%s") (hatch edge 0.5) (connect_pads (clearance 0)) (min_thickness 0.25) (keepout %s) '
            "(fill (thermal_gap 0.5) (thermal_bridge_width 0.5)) %s)" % (layers, uid(n), rules, polygons_text(polys)))


def pour(polys, net="GND", n=2):
    return ('(zone (net "%s") (layer "F.Cu") (uuid "%s") (hatch edge 0.5) (connect_pads (clearance 0.2)) '
            "(min_thickness 0.25) (fill yes (thermal_gap 0.5) (thermal_bridge_width 0.5) (island_removal_mode 1)) "
            "%s)" % (net, uid(n), polygons_text(polys)))


def part(ref, x, y, n, half=1.0, extra=""):
    return ('(footprint "T:%s" (layer "F.Cu") (uuid "%s") (at %s %s) '
            '(property "Reference" "%s" (at 0 0 0) (layer "F.SilkS") (uuid "%s")) '
            '(property "Value" "v" (at 0 0 0) (layer "F.Fab") (uuid "%s")) (attr smd) '
            "(fp_rect (start -%s -%s) (end %s %s) (stroke (width 0.05) (type solid)) (fill no) "
            '(layer "F.CrtYd") (uuid "%s")) %s (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu" "F.Mask") '
            '(net "%s") (uuid "%s")))' % (ref, uid(n), x, y, ref, uid(n + 1), uid(n + 2), half, half, half, half,
                                          uid(n + 3), extra, ref, uid(n + 4)))


def board(*items):
    return ('(kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0") (general (thickness 1.6)) '
            '(paper "A4") (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) '
            '(5 "F.SilkS" user) (25 "Edge.Cuts" user) (31 "F.CrtYd" user) (35 "F.Fab" user)) '
            '(setup (pad_to_mask_clearance 0)) (gr_rect (start 0 0) (end 50 50) (stroke (width 0.05) (type solid)) '
            '(fill no) (layer "Edge.Cuts") (uuid "%s"))\n%s)\n' % (uid(0), "\n".join(items)))


GRID = [(2.5 + 3 * i, 2.5 + 3 * j) for i in range(16) for j in range(16)]


def tracks():
    return ['(segment (start %s %s) (end %s %s) (width 0.2) (layer "F.Cu") (net "T%d") (uuid "%s"))' %
            (round(x - 0.1, 3), y, round(x + 0.1, 3), y, k, uid(1000 + k)) for k, (x, y) in enumerate(GRID)]


def vias():
    return ['(via (at %s %s) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "V%d") (uuid "%s"))' %
            (x, y, k, uid(2000 + k)) for k, (x, y) in enumerate(GRID)]


def dsn_areas(text):
    """Each keepout and plane of a DSN: (kind, layer, outline, windows). The start point of a ring and a
    repeated last point have no effect."""
    def ring(coords):
        v = [round(float(c), 3) for c in coords.split()]
        pts = list(zip(v[::2], v[1::2]))
        if len(pts) > 1 and pts[0] == pts[-1]:
            pts.pop()
        return tuple(min((r[i:] + r[:i] for r in (pts, pts[::-1]) for i in range(len(r))), default=()))
    out = []
    poly = r'\(polygon\s+"?([^\s"]+)"?\s+[\d.]+\s+([-\d.e+\s]*)\)'
    area = r'\((keepout|wire_keepout|via_keepout|plane)\s+(?:"[^"]*"|\S+)\s+%s((?:\s*\(window\s+\(polygon[^)]*\)\s*\))*)'
    for m in re.finditer(area % poly, text):
        windows = tuple(sorted(ring(w[1]) for w in re.findall(poly, m.group(4))))
        out.append((m.group(1), m.group(2), ring(m.group(3)), windows))
    return sorted(out)


class NoSwigZones(unittest.TestCase):
    def dsn(self, *items, **kw):
        return ns.export_dsn_text(board(*items), "t.dsn", **kw)

    def test_keepout_and_plane_have_windows(self):
        for item, kind, kw in ((keepout([OUTER, CUTOUT]), "keepout", {}),
                               (keepout([OUTER, CUTOUT], ("tracks",)), "wire_keepout", {}),
                               (keepout([OUTER, CUTOUT], ("vias",)), "via_keepout", {}),
                               (pour([OUTER, CUTOUT]), "plane", {"keep_pours": True})):
            with self.subTest(kind=kind):
                areas = dsn_areas(self.dsn(item, **kw))
                self.assertEqual(len(areas), 1)
                self.assertEqual(areas[0][:2], (kind, "F.Cu"))
                self.assertEqual(areas[0][3], (((18000.0, -32000.0), (18000.0, -18000.0), (32000.0, -18000.0),
                                                (32000.0, -32000.0)),))

    def test_rule_area_in_a_footprint(self):
        text = self.dsn(part("U1", 25, 25, 10, extra=keepout([OUTER, CUTOUT])))
        self.assertEqual([len(a[3]) for a in dsn_areas(text)], [1])
        self.assertIn("(window (polygon F.Cu 0  -7000 7000", text)

    def test_unusual_polygons(self):
        windows = {"no cutout": 0, "one": 1, "two": 2, "polygon in the cutout": 2, "two points": 0,
                   "one point": 0, "empty": 0, "empty first": 1}
        for name, count in windows.items():
            with self.subTest(name):
                self.assertEqual([len(a[3]) for a in dsn_areas(self.dsn(keepout(CASES[name])))], [count])
        self.assertEqual(dsn_areas(self.dsn(keepout(CASES["two points first"]))), [])
        outer = polygons_text([OUTER])
        self.assertEqual(len(dsn_areas(self.dsn(keepout([OUTER]).replace(outer, outer + "(polygon)")))), 1)

    # tests/test_zone_cutouts.cpp has the same inputs for the C++ reader in the next two tests.
    def rings(self, polygons):
        return ns._zone_rings(ns.parse_sexpr("(zone %s)" % polygons)[0])

    def test_the_points_in_the_file_select_the_outline(self):
        outer, cutout = polygons_text([OUTER]), polygons_text([CUTOUT])
        ring = self.rings(outer + cutout)
        self.assertEqual((len(ring[0]), [len(c) for c in ring[1]]), (4, [4]))
        for none in ("(polygon)", "(polygon (pts))", "(polygon (pts ()))", "(polygon (pts (other 1 2)))"):
            with self.subTest(none):
                self.assertEqual(self.rings(none + outer + cutout), ring)
                self.assertEqual(self.rings(outer + none + cutout), ring)
        # This reader reads the arcs of an outline, and the C++ reader does not. The next polygon is a
        # cutout in the two readers.
        outline, cutouts = self.rings("(polygon (pts (arc (start 40 25) (mid 25 40) (end 10 25))"
                                      " (arc (start 10 25) (mid 25 10) (end 40 25))))" + cutout)
        self.assertGreater(len(outline), 4)
        self.assertEqual(cutouts, ring[1])
        self.assertEqual(self.rings("(polygon (pts (arc)))" + cutout), ([], ring[1]))

    def test_an_incomplete_point_in_a_cutout_is_an_error(self):
        def read(points):
            outer = polygons_text([OUTER])
            return self.dsn(keepout([OUTER]).replace(outer, outer + "(polygon (pts %s))" % points))
        arc, rest = ["(start 32 25)", "(mid 25 32)", "(end 18 25)"], " (xy 18 18) (xy 32 18)"
        self.assertEqual([len(a[3]) for a in dsn_areas(read("(arc %s)" % "".join(arc) + rest))], [1])
        bad = ["(xy 32)", "(xy 32 x)"]
        for i in range(3):
            name = arc[i].split()[0]
            bad += ["(arc %s)" % "".join([*arc[:i], b, *arc[i + 1:]])
                    for b in ("", name + ")", name + " 2)", name + " 2 x)")]
        for points in bad:
            with self.subTest(points), self.assertRaisesRegex(ValueError, "incomplete point"):
                read(points + rest)
        for name, error in (("zone-cutout-arc", False), ("zone-cutout-arc-point", True)):
            path = os.path.join(HERE, "..", "..", "fuzz", "regressions", name + ".kicad_pcb")
            with self.subTest(name), open(path, encoding="utf-8") as f:
                zone = ns.parse_sexpr(f.read())[0].find("zone")
                if error:
                    self.assertRaisesRegex(ValueError, "incomplete point", ns._zone_rings, zone)
                else:
                    self.assertEqual(ns._zone_rings(zone), ([], []))

    def test_mask_opening_in_the_cutout_of_an_unfilled_pour(self):
        """A mask opening above a pour takes its net. An opening above the cutout does not."""
        for polys, openings in (([OUTER, CUTOUT], {(25, 25): False, (11, 25): True, (35, 25): True}),
                                (CASES["two"], {(16, 25): False, (32, 25): False, (24.5, 25): True})):
            for (x, y), has_net in openings.items():
                with self.subTest(cutouts=len(polys) - 1, x=x):
                    text = self.dsn(pour(polys), '(gr_rect (start %s %s) (end %s %s) (stroke (width 0) (type solid)) '
                                    '(fill yes) (layer "F.Mask") (uuid "%s"))' % (x, y, x + 1, y + 1, uid(50)),
                                    keep_pours=True)
                    names = re.findall(r"kr_graphic\|[^\"\s]*", text)
                    self.assertTrue(names)
                    self.assertEqual(["net=" in n for n in names], [has_net] * len(names), names)


@unittest.skipUnless(LIVE or REQUIRE_LIVE, "pcbnew, kicad-cli and KR_ROUTER are required")
class KiCadZones(unittest.TestCase):
    def setUp(self):
        self.assertTrue(LIVE, "KR_REQUIRE_LIVE=1 needs pcbnew, kicad-cli and KR_ROUTER")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = tmp.name

    def write(self, text, name="b.kicad_pcb"):
        path = os.path.join(self.dir, name)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        return path

    def not_allowed(self, path, *args):
        """The items that KiCad's DRC finds in a rule area."""
        out = path + ".drc.json"
        r = subprocess.run([KICAD_CLI, "pcb", "drc", "--format", "json", "--severity-all", *args, "-o", out, path],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        with open(out, encoding="utf-8") as f:
            found = [v for v in json.load(f)["violations"] if v["type"] == "items_not_allowed"]
        self.assertLess(len(found), 199, "KiCad stops at 199 violations of one type")
        return [v["items"][0]["description"] for v in found]

    def audit_count(self, path):
        out = path + ".audit.json"
        r = subprocess.run([ROUTER, "--audit-board", "--pcb-in", path, "--audit-json", out],
                           capture_output=True, text=True)
        self.assertIn(r.returncode, (0, 2, 3), r.stdout + r.stderr)
        with open(out, encoding="utf-8") as f:
            verdict = json.load(f)["verdict"]
        found = re.search(r"DRC failed with (\d+) violation", verdict["summary"])
        self.assertEqual(found is not None, verdict["verdict"] == "drc-failed", verdict)
        return int(found.group(1)) if found else 0

    def test_tracks_and_vias(self):
        for name, polys in CASES.items():
            if name == "two points first":
                continue  # KiCad has no constant rule for this outline, and does not write it.
            for kind, items in (("tracks", tracks()), ("vias", vias())):
                with self.subTest(name, kind=kind):
                    free = self.audit_count(self.write(board(*items)))
                    path = self.write(board(keepout(polys, (kind,)), *items))
                    self.assertEqual(self.audit_count(path) - free, len(self.not_allowed(path)))

    def test_pads_and_footprints(self):
        """tests/test_zone_cutouts.cpp uses the same parts and expects the same results."""
        parts = [part("IN", 25, 25, 100), part("RING", 14, 25, 110), part("RIM", 18.5, 25, 120),
                 part("TOUCH", 19, 29, 130), part("AROUND", 25, 25, 140, half=8)]
        path = self.write(board(keepout([OUTER, CUTOUT], ("footprints",)), *parts))
        self.assertEqual(sorted(self.not_allowed(path)), ["Footprint AROUND", "Footprint RIM", "Footprint RING"])
        path = self.write(board(keepout([OUTER, CUTOUT], ("pads",)), *parts, part("PAD_RIM", 18.3, 21, 150)))
        self.assertEqual(sorted(re.search(r"\[(\w+)\]", d).group(1) for d in self.not_allowed(path)),
                         ["PAD_RIM", "RING"])

    def test_pours(self):
        """KiCad fills the cutout of a keepout, and does not fill the cutout of a pour."""
        def fill(*items):
            path = self.write(board(*items))
            self.assertEqual(self.not_allowed(path, "--refill-zones", "--save-board"), [])
            b = pcbnew.LoadBoard(path)
            poly = [z for z in b.Zones() if not z.GetIsRuleArea()][0].GetFilledPolysList(pcbnew.F_Cu)
            return path, [poly.Contains(pcbnew.VECTOR2I(int(x * 1e6), int(y * 1e6)))
                          for x, y in ((25, 25), (14, 25), (45, 25))]
        whole = rect(2, 2, 48, 48)
        part_in = part("GND", 25, 25, 100)
        for polys, expected in (([OUTER, CUTOUT], [True, False, True]), ([OUTER], [False, False, True])):
            _, inside = fill(keepout(polys, ("copperpour",)), pour([whole]), part_in, part("GND", 45, 25, 110))
            self.assertEqual(inside, expected)
        # The audit agrees about a filled pour in the cutout.
        path, inside = fill(keepout([OUTER, CUTOUT], ("copperpour",)), pour([rect(20, 20, 30, 30)]), part_in)
        self.assertEqual((inside[0], self.audit_count(path)), (True, 0))
        self.assertEqual(fill(pour([OUTER, CUTOUT]), part("GND", 14, 25, 100))[1], [False, True, False])

    def test_dsn_has_the_areas_of_kicad(self):
        """Compare the cases that KiCad can write: it saves one outline and its cutouts."""
        rules = [keepout([OUTER, CUTOUT], ("tracks", "vias")), keepout(CASES["two"], ("tracks", "vias")),
                 keepout([OUTER, CUTOUT], ("tracks",)), keepout([OUTER, CUTOUT], ("vias",)),
                 keepout([OUTER, CUTOUT], ("tracks", "vias"), '(layers "F.Cu" "B.Cu")'),
                 pour([OUTER, CUTOUT]), pour(CASES["two"]),
                 part("U1", 25, 25, 100, extra=keepout([OUTER, CUTOUT], ("tracks", "vias")))]
        for i, item in enumerate(rules):
            with self.subTest(i):
                path = self.write(board(item), "d%d.kicad_pcb" % i)
                b = pcbnew.LoadBoard(path)
                self.assertTrue(pcbnew.ExportSpecctraDSN(b, path + ".dsn"))
                with open(path + ".dsn", encoding="utf-8") as f:
                    want = dsn_areas(f.read())
                self.assertTrue(want and all(a[3] for a in want), want)
                with open(path, encoding="utf-8") as f:
                    self.assertEqual(dsn_areas(ns.export_dsn_text(f.read(), "d.dsn", keep_pours=True)), want)

    def test_kicad_saves_one_outline_with_its_cutouts(self):
        path = self.write(board(keepout(CASES["two"])))
        b = pcbnew.LoadBoard(path)
        pcbnew.SaveBoard(path, b)
        with open(path, encoding="utf-8") as f:
            zone = ns.parse_board(f.read())["zones"][0]
        self.assertEqual(sorted(sorted(r) for r in [zone["outline"], *zone["cutouts"]]),
                         sorted(sorted((x * 1000000, y * 1000000) for x, y in r) for r in CASES["two"]))


if __name__ == "__main__":
    unittest.main()
