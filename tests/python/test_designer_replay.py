#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 227: one fixture for each class of the designer's copper."""
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import designer_replay as dr  # noqa: E402

LAYERS = '(0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user)'
FOUR = ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"]
RULES = {"width": 200.0, "narrow": 150.0, "min_width": 0.0, "via": 600.0, "drill": 300.0, "pads": 2.0}


def pad(ref, x, y, net="A", kind="smd", layers='"F.Cu"', size=1.0):
    drill = " (drill 0.5)" if kind == "thru_hole" else ""
    return (f'(footprint "f" (layer "F.Cu") (at {x} {y}) (property "Reference" "{ref}")'
            f' (pad "1" {kind} rect (at 0 0) (size {size} {size}){drill} (layers {layers}) (net "{net}")'
            f' (uuid "{ref}")))')


def track(x1, y1, x2, y2, width=0.2, layer="F.Cu", net="A", uuid="t"):
    return (f'(segment (start {x1} {y1}) (end {x2} {y2}) (width {width}) (layer "{layer}") (net "{net}")'
            f' (uuid "{uuid}"))')


def via(x, y, size=0.6, drill=0.3, layers='"F.Cu" "B.Cu"', net="A", uuid="v"):
    return f'(via (at {x} {y}) (size {size}) (drill {drill}) (layers {layers}) (net "{net}") (uuid "{uuid}"))'


def zone(points, layer="F.Cu", net="A"):
    pts = " ".join(f"(xy {x} {y})" for x, y in points)
    return (f'(zone (net "{net}") (layer "{layer}") (polygon (pts {pts}))'
            f' (filled_polygon (layer "{layer}") (pts {pts})))')


def board(*items):
    return (f'(kicad_pcb (version 20260206) (generator "test") (general (thickness 1.6)) (layers {LAYERS})'
            f' (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts"))'
            f' {" ".join(items)})')


PADS = pad("P1", 10, 10), pad("P2", 20, 10)


class ClassFixtures(unittest.TestCase):
    """Each fixture joins P1 to P2. The grid is 100 um with a line through 0."""

    def replay(self, *copper, pads=PADS, layers=None, use_fills=True, rules=RULES):
        design = dr.ns.parse_board(board(*pads, *copper))
        graph = dr.DesignerCopper(design, {"A"})
        ends = {p["ref"]: graph.names[id(p)] for p in graph.pads["A"]}
        ends = {ends["P1"]}, {ends["P2"]}
        path = graph.path("A", *ends, use_fills=False) or (graph.path("A", *ends) if use_fills else None)
        if path is None:
            return None
        tracks, vias = graph.geometry("A", path)
        layers = {l: l for l in FOUR} if layers is None else layers
        classes, facts = dr.classify(tracks, vias, path["fills"], rules, (100.0, 0.0, 0.0), graph.pads["A"], layers)
        self.facts = path, tracks, vias, facts
        return classes

    def test_none(self):
        self.assertEqual(self.replay(track(10, 10, 12, 10), track(12, 10, 14, 12), track(14, 12, 18, 12),
                                     track(18, 12, 20, 10)), ["none"])
        self.assertEqual(self.replay(track(10, 10, 14, 10), via(14, 10), track(14, 10, 16, 10, layer="B.Cu"),
                                     via(16, 10), track(16, 10, 20, 10)), ["none"])

    def test_off_grid(self):
        for y in (10.05, 9.97):
            self.assertEqual(self.replay(track(10, y, 20, y)), ["off-grid"])
        # The diagonal line has the offset, although each axis is on a multiple of 50 um.
        self.assertEqual(self.replay(track(10, 10, 12, 10), track(12, 10, 14.05, 12.05),
                                     track(14.05, 12.05, 17.95, 12.05), track(17.95, 12.05, 20, 10)), ["off-grid"])
        self.assertEqual(self.replay(track(10, 10, 14.05, 10), via(14.05, 10), track(14.05, 10, 16, 10, layer="B.Cu"),
                                     via(16, 10), track(16, 10, 20, 10)), ["off-grid"])

    def test_free_angle(self):
        self.assertEqual(self.replay(track(10, 10, 15, 11), track(15, 11, 20, 10)), ["free-angle"])
        # The router makes a short stub of any angle from a pad to a grid point.
        for x, y, classes in ((10.7, 10.2, ["none"]), (10.7, 10.23, ["off-grid", "free-angle"]),
                              (10.9, 10.2, ["free-angle"])):
            self.assertEqual(self.replay(track(10.45, 10.13, x, y), track(x, y, 19, y), track(19, y, 19.6, y)),
                             classes, (x, y))

    def test_arc(self):
        arc = '(arc (start 10 10) (mid 15 5) (end 20 10) (width 0.2) (layer "F.Cu") (net "A") (uuid "a"))'
        self.assertEqual(self.replay(arc), ["arc"])
        path, tracks = self.facts[:2]
        self.assertAlmostEqual(path["mm"], 15.708, places=2)
        self.assertGreater(len(tracks[0]["pts"]), 8)

    def test_narrow_track(self):
        self.assertEqual(self.replay(track(10, 10, 20, 10, width=0.15)), ["narrow-track"])
        # Neck-down makes the narrow width near a pad. It never goes below the narrow width.
        near = [track(10, 10, 11.4, 10, width=0.15), track(11.4, 10, 20, 10)]
        self.assertEqual(self.replay(*near), ["none"])
        near[0] = track(10, 10, 11.4, 10, width=0.1)
        self.assertEqual(self.replay(*near), ["narrow-track"])

    def test_small_via(self):
        for size, drill in ((0.5, 0.3), (0.6, 0.2)):
            self.assertEqual(self.replay(track(10, 10, 14, 10), via(14, 10, size, drill),
                                         track(14, 10, 16, 10, layer="B.Cu"), via(16, 10), track(16, 10, 20, 10)),
                             ["small-via"])

    def test_via_in_pad(self):
        # The via touches the through-hole pad of another part of the net.
        hole = pad("P3", 14, 10, kind="thru_hole", layers='"*.Cu"')
        end = track(14.7, 10, 16, 10, layer="B.Cu"), via(16, 10), track(16, 10, 20, 10)
        self.assertEqual(self.replay(track(10, 10, 14, 10), via(14.7, 10), *end, pads=(*PADS, hole)), ["via-in-pad"])
        # The router puts vias in surface pads. This is not a class.
        self.assertEqual(self.replay(via(10, 10), track(10, 10, 16, 10, layer="B.Cu"), via(16, 10),
                                     track(16, 10, 20, 10)), ["none"])
        self.assertEqual(self.facts[3]["surface_pad_vias"], 1)

    def test_partial_via(self):
        for span in ('"F.Cu" "In1.Cu"', '"F.Cu" "In2.Cu"'):
            self.assertEqual(self.replay(track(10, 10, 14, 10), via(14, 10, layers=span),
                                         track(14, 10, 16, 10, layer="In1.Cu"), via(16, 10, layers=span),
                                         track(16, 10, 20, 10)), ["partial-via"])

    def test_pour(self):
        area = [(9, 9), (21, 9), (21, 11), (9, 11)]
        self.assertEqual(self.replay(zone(area)), ["pour"])
        path, tracks, vias = self.facts[:3]
        self.assertEqual((path["mm"], tracks, vias), (10.0, [], []))
        self.assertIsNone(self.replay(zone(area), use_fills=False))
        self.assertIsNone(self.replay(zone(area, layer="B.Cu")))
        # A track and a via reach a plane. The path has their copper, and no probe via.
        inner = [(13, 9), (17, 9), (17, 11), (13, 11)]
        self.assertEqual(self.replay(track(10, 10, 14, 10), via(14, 10), zone(inner, "In1.Cu"), via(16, 10),
                                     track(16, 10, 20, 10)), ["pour"])
        self.assertEqual([len(x) for x in self.facts[1:3]], [2, 2])
        self.assertEqual(self.replay(track(10, 10, 14, 10), zone(inner), track(16, 10, 20, 10)), ["pour"])
        self.assertEqual([len(x) for x in self.facts[1:3]], [2, 0])

    def test_a_track_path_has_priority_over_a_pour(self):
        area = [(9, 9), (21, 9), (21, 11), (9, 11)]
        self.assertEqual(self.replay(track(10, 10, 10, 14), track(10, 14, 20, 14), track(20, 14, 20, 10), zone(area)),
                         ["none"])

    def test_track_that_crosses_a_fill(self):
        inner = [(14, 9), (21, 9), (21, 11), (14, 11)]
        self.assertEqual(self.replay(track(10, 10, 15, 10), track(15, 10, 15, 14), track(12, 14, 18, 14), zone(inner)),
                         ["pour"])
        small = zone([(13, 4), (15, 4), (15, 6), (13, 6)])
        crossing = dr.ns.parse_board(board(*PADS, track(10, 5, 10, 10), track(10, 5, 18, 5), small))
        contacts = dr.DesignerCopper(crossing, {"A"}).contacts["A"][0]
        self.assertEqual(len(contacts), 1)

    def test_unusable_layer(self):
        steps = (track(10, 10, 14, 10), via(14, 10), track(14, 10, 16, 10, layer="In1.Cu"), via(16, 10),
                 track(16, 10, 20, 10))
        self.assertEqual(self.replay(*steps), ["none"])
        usable = {l: l for l in FOUR if l != "In1.Cu"}
        self.assertEqual(self.replay(*steps, layers=usable), ["unusable-layer"])

    def test_more_than_one_class(self):
        self.assertEqual(self.replay(track(10, 10, 15, 11, width=0.1), track(15, 11, 20, 10)),
                         ["free-angle", "narrow-track"])

    def test_no_path(self):
        self.assertIsNone(self.replay(track(10, 10, 14, 10)))


class Geometry(unittest.TestCase):
    def test_lattice(self):
        text = board(*(via(1.03 + 0.1 * k, 2.06) for k in range(5)), via(3.111, 3.222))
        grid, x, y = dr.lattice(dr.ns.parse_board(text), 100)
        self.assertEqual(grid, 100)
        self.assertAlmostEqual(x, 30)
        self.assertAlmostEqual(y, 60)
        with self.assertRaisesRegex(ValueError, "no copper"):
            dr.lattice(dr.ns.parse_board(board()), 100)

    def test_match_pads(self):
        routed = dr.ns.parse_board(board(pad("P1", 10, 10, "OLD"), pad("P2", 20, 10), pad("P3", 30, 10),
                                         pad("P4", 5, 5, layers='"B.Cu"')))
        design = dr.ns.parse_board(board(pad("X", 10.004, 10, "NEW"), pad("P2", 20, 10), pad("Q", 20, 10, "B"),
                                         pad("P4", 5, 5)))
        # P2 has two pads at one position. The same reference selects one. P4 is on the other side.
        self.assertEqual(dr.match_pads(routed, design), {0: 0, 1: 1})

    def test_open_groups(self):
        routed = dr.ns.parse_board(board(*PADS, pad("P3", 30, 10), track(10, 10, 14, 10, uuid="tail"),
                                         track(20, 10, 30, 10, uuid="join"), via(30, 10, uuid="hole")))

        def item(uuid, x):
            return {"uuid": uuid, "description": uuid, "pos": {"x": x, "y": 10}}
        entries = [{"items": [item("P1", 10), item("P2", 20)]}, {"items": [item("tail", 10), item("hole", 30)]}]
        self.assertEqual(dr.open_groups(routed, entries), [([0], [1, 2])] * 2)
        with self.assertRaisesRegex(ValueError, "does not have the item 'gone'"):
            dr.open_groups(routed, [{"items": [item("gone", 1), item("P1", 10)]}])


VERIFIER = os.environ.get("KR_VERIFY_FIXTURE")


@unittest.skipUnless(VERIFIER or os.environ.get("KR_REQUIRE_LIVE") == "1", "needs KR_VERIFY_FIXTURE")
class Boards(unittest.TestCase):
    """The full tool with the exact verifier, on a DSN that the SWIG-free export writes.

    The net rules in that DSN are 0.25 mm for a track and 0.8 mm with a 0.4 mm drill for a via."""

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir)

    def write(self, pads, items, design=None):
        base = os.path.join(self.dir, "b")
        source, routed = board(*pads), board(*pads, track(2, 2, 4, 2, net="Z"))
        for path, text in ((base + ".kicad_pcb", source), (base + ".routed.kicad_pcb", routed),
                           (base + ".dsn", dr.ns.export_dsn_text(source, "b.dsn")),
                           (base + ".route.json", '{"grid_um": 100}'),
                           (base + ".routed.drc.json", json.dumps({"unconnected_items": items}))):
            Path(path).write_text(text, encoding="utf-8")
        if design is not None:
            Path(self.dir, "design.kicad_pcb").write_text(board(*design), encoding="utf-8")
        return os.path.join(self.dir, "design.kicad_pcb")

    @staticmethod
    def edge(a, b):
        return {"items": [{"uuid": u, "description": u, "pos": {"x": 0, "y": 0}} for u in (a, b)]}

    def test_paths_and_violations(self):
        other = pad("Q1", 15, 10.4, "B", size=0.4), pad("Q2", 15, 20, "B", size=0.4)
        pads = (*PADS, *other, pad("P3", 30, 10), pad("P4", 30, 30), pad("P5", 35, 35))
        items = [self.edge("P1", "P2"), self.edge("P2", "P3"), self.edge("P3", "P4"), self.edge("P4", "P5")]
        design = (pad("P1", 10, 10, "N"), pad("P2", 20, 10, "N"), pad("P3", 30, 10, "N"), pad("P4", 30, 30, "M"),
                  *other, track(10, 10, 20, 10, net="N", width=0.25), track(20, 10, 30, 10, net="N", width=0.25),
                  track(25, 10.25, 25, 20, net="B", width=0.25))
        path = self.write(pads, items, design)
        rows = dr.replay_board(self.dir, "b", path, VERIFIER)
        self.assertEqual([r["result"] for r in rows], ["path", "path", "pads on different designer nets",
                                                       "pads not on the designer board"])
        self.assertEqual([r["classes"] for r in rows], [["none"], ["none"], [], []])
        self.assertEqual([r["edge"] for r in rows], [1, 2, 3, 4])
        # Q1 is 0.1 mm from the first track. The designer's own track is near the second one.
        self.assertTrue(any("Q1" in v["what"] or v["other"] == "B" for v in rows[0]["checks"]["rule"]))
        self.assertEqual(rows[0]["checks"]["copper"], [])
        self.assertEqual(rows[1]["checks"]["rule"], [])
        self.assertEqual({v["other"] for v in rows[1]["checks"]["copper"]}, {"B"})

    def test_a_pour_and_no_path(self):
        area = [(9, 9), (21, 9), (21, 11), (9, 11)]
        pads = (*PADS, pad("P3", 30, 10))
        path = self.write(pads, [self.edge("P1", "P2"), self.edge("P1", "P3")], (*pads, zone(area)))
        rows = dr.replay_board(self.dir, "b", path, VERIFIER)
        self.assertEqual([r["result"] for r in rows], ["path", "not joined on the designer board"])
        self.assertEqual((rows[0]["classes"], rows[0]["fills"]), (["pour"], 1))
        self.assertEqual(rows[0]["checks"], {"margin": [], "rule": [], "copper": []})

    def test_the_order_of_the_file_changes_nothing(self):
        # `kicad-cli pcb upgrade` writes the tracks and vias of an old board in a new order each time.
        # The two paths have the same length. Only one is narrow.
        copper = [t for y, width in ((14, 0.25), (6, 0.15)) for t in (
            track(10, 10, 10, y, width), track(10, y, 14, y, width), via(14, y, 0.8, 0.4),
            track(14, y, 16, y, width, "B.Cu"), via(16, y, 0.8, 0.4), track(16, y, 20, y, width),
            track(20, y, 20, 10, width))]
        rows = [dr.replay_board(self.dir, "b", self.write(PADS, [self.edge("P1", "P2")], (*PADS, *order)), VERIFIER)
                for order in (copper, copper[::-1])]
        self.assertEqual(rows[0][0]["result"], "path")
        self.assertEqual(*rows)

    def test_partial_via_reaches_the_verifier(self):
        near = pad("Q1", 14, 10.6, "B", size=0.4), pad("Q2", 14, 20, "B", size=0.4)
        span = '"F.Cu" "In1.Cu"'
        pads = (*PADS, *near)
        design = (*pads, track(10, 10, 14, 10, width=0.25), via(14, 10, 0.8, 0.4, span),
                  track(14, 10, 16, 10, layer="In1.Cu", width=0.25), via(16, 10, 0.8, 0.4, span),
                  track(16, 10, 20, 10, width=0.25))
        rows = dr.replay_board(self.dir, "b", self.write(pads, [self.edge("P1", "P2")], design), VERIFIER)
        self.assertEqual(rows[0]["classes"], ["partial-via"])
        self.assertTrue(rows[0]["checks"]["rule"])

    def test_command_and_missing_board(self):
        path = self.write(PADS, [self.edge("P1", "P2")], (*PADS, track(10, 10, 20, 10, width=0.25)))
        out = os.path.join(self.dir, "rows.json")
        text = io.StringIO()
        with contextlib.redirect_stdout(text):
            self.assertEqual(dr.main([self.dir, "b", path, "--verifier", VERIFIER, "--json", out]), 0)
        self.assertEqual(text.getvalue().split("\n")[:3], ["b: 1 open connections", "  path: 1", "  none: 1"])
        self.assertEqual(len(json.loads(Path(out).read_text(encoding="utf-8"))), 1)
        rows = dr.replay_board(self.dir, "b", None, VERIFIER)
        self.assertEqual([(r["result"], r["classes"]) for r in rows], [("no designer board", [])])
        two = Path(path).read_text(encoding="utf-8").replace('(4 "In1.Cu" signal) (6 "In2.Cu" signal) ', "")
        Path(path).write_text(two, encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "different number of copper layers"):
            dr.replay_board(self.dir, "b", path, VERIFIER)

    def test_verifier_errors(self):
        self.write(PADS, [])
        dsn = os.path.join(self.dir, "b.dsn")
        for rules, request, why in (([], "wire\t1\tNO\tF.Cu\t200\t0\t0\t1\t1", "unknown name"),
                                    ([], "wire\t1\tA\tF.Cu\t200\t0\t0", "bad replay request"),
                                    ([], "arc\t1", "bad replay request"),
                                    (["--other-um", "1"], "", "bad rule")):
            with self.assertRaisesRegex(RuntimeError, why):
                dr.run_verifier(VERIFIER, dsn, rules, [request])
        two = ["wire\t1\tA\tF.Cu\t200\t0\t0\t1\t1", "wire\t1\tB\tF.Cu\t200\t0\t0\t1\t1"]
        self.write((*PADS, pad("Q1", 30, 30, "B"), pad("Q2", 35, 30, "B")), [])
        with self.assertRaisesRegex(RuntimeError, "two nets"):
            dr.run_verifier(VERIFIER, dsn, [], two)


if __name__ == "__main__":
    unittest.main()
