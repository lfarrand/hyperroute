# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 36: a pad that is not wholly inside the board outline is off the board. The
benchmark does not count connections to it, for any router, and always says how many it left
out. The geometry, the counts, the tables, the history page and the gate, without KiCad; and,
where KiCad's Python module and a router are at hand, that KiCad's geometry and the router's
name the same pads on a board made for it."""
import contextlib
import io
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))

import bench  # noqa: E402
import bench_history as bh  # noqa: E402
import ci_regression  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

try:
    import pcbnew  # noqa: F401
    HAVE_KICAD = True
except Exception:  # noqa: BLE001 - any failure to load KiCad's module means "not here"
    HAVE_KICAD = False

OUTSIDE, ACROSS, CUT = kr.OFF_BOARD_WHY


def box(x0, y0, x1, y1):
    return [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]


BOARD = box(0, 0, 20000, 10000)


class Geometry(unittest.TestCase):
    def place(self, poly, outers=(BOARD,), holes=()):
        return kr.pad_place(list(outers), list(holes), [poly])

    def test_inside_outside_across_and_touching(self):
        self.assertEqual(self.place(box(5000, 4000, 6000, 5000)), "")
        self.assertEqual(self.place(box(30000, 4000, 31000, 5000)), OUTSIDE)
        self.assertEqual(self.place(box(-2000, -2000, -1000, -1000)), OUTSIDE)
        # Across the edge, whichever side most of it is on.
        self.assertEqual(self.place(box(-100, 4000, 900, 5000)), ACROSS)
        self.assertEqual(self.place(box(-900, 4000, 100, 5000)), ACROSS)
        self.assertEqual(self.place(box(19500, 9500, 20500, 10500)), ACROSS)  # over a corner
        # Touching the outline is not inside it; one unit clear is.
        self.assertEqual(self.place(box(0, 4000, 1000, 5000)), ACROSS)
        self.assertEqual(self.place(box(1, 4000, 1001, 5000)), "")
        self.assertEqual(self.place(box(-1000, 4000, 0, 5000)), ACROSS)  # touching from outside
        self.assertEqual(self.place(box(-1001, 4000, -1, 5000)), OUTSIDE)
        self.assertEqual(self.place(box(5000, 9000, 6000, 10000)), ACROSS)  # a corner of the pad on the edge
        # A pad larger than the board, every edge of the board inside it.
        self.assertEqual(self.place(box(-1000, -1000, 21000, 11000)), ACROSS)

    def test_no_outline_means_nothing_is_off_the_board(self):
        self.assertEqual(kr.pad_place([], [], [box(1e9, 1e9, 2e9, 2e9)]), "")
        self.assertEqual(kr.pad_place([[(0, 0), (1, 1)]], [], [box(5, 5, 6, 6)]), "")  # not a closed outline
        self.assertEqual(kr.pad_place([], [box(0, 0, 10, 10)], [box(2, 2, 3, 3)]), "")  # a hole in nothing
        self.assertEqual(kr.pad_place([BOARD], [], []), "")       # a pad with no copper
        self.assertEqual(kr.pad_place([BOARD], [], [[]]), "")

    def test_a_cut_out(self):
        hole = box(8000, 3000, 12000, 7000)
        self.assertEqual(self.place(box(9500, 4500, 10500, 5500), holes=[hole]), CUT)   # wholly in the hole
        self.assertEqual(self.place(box(7500, 4500, 8500, 5500), holes=[hole]), CUT)    # across its edge
        self.assertEqual(self.place(box(7000, 4500, 8000, 5500), holes=[hole]), CUT)    # touching it
        self.assertEqual(self.place(box(6999, 4500, 7999, 5500), holes=[hole]), "")
        self.assertEqual(self.place(box(7000, 2000, 13000, 8000), holes=[hole]), CUT)   # the hole is inside the pad
        self.assertEqual(self.place(box(1000, 1000, 2000, 2000), holes=[hole, [(0, 0), (1, 1)]]), "")
        # The outline decides first.
        self.assertEqual(self.place(box(30000, 0, 31000, 1000), holes=[hole]), OUTSIDE)
        self.assertEqual(self.place(box(-500, 4000, 500, 5000), holes=[box(-1000, 3000, 1000, 6000)]), ACROSS)

    def test_several_outlines_and_an_outline_within_an_outline(self):
        second = box(30000, 0, 40000, 10000)
        self.assertEqual(self.place(box(35000, 4000, 36000, 5000), outers=[BOARD, second]), "")
        self.assertEqual(self.place(box(24000, 4000, 25000, 5000), outers=[BOARD, second]), OUTSIDE)
        self.assertEqual(self.place(box(19000, 4000, 31000, 5000), outers=[BOARD, second]), ACROSS)
        inner = box(8000, 3000, 12000, 7000)  # even-odd, as the router reads a DSN boundary
        self.assertEqual(self.place(box(9500, 4500, 10500, 5500), outers=[BOARD, inner]), OUTSIDE)
        self.assertEqual(self.place(box(4000, 4500, 5000, 5500), outers=[BOARD, inner]), "")
        # An L: the notch is inside the outline's box and outside the board.
        ell = [(0, 0), (20000, 0), (20000, 5000), (10000, 5000), (10000, 10000), (0, 10000)]
        self.assertEqual(self.place(box(14000, 7000, 15000, 8000), outers=[ell]), OUTSIDE)
        self.assertEqual(self.place(box(14000, 2000, 15000, 3000), outers=[ell]), "")
        self.assertEqual(self.place(box(9500, 7000, 10500, 8000), outers=[ell]), ACROSS)

    def test_every_polygon_of_a_pad_is_judged(self):
        inside, out, over = box(5000, 4000, 6000, 5000), box(30000, 4000, 31000, 5000), box(-500, 4000, 500, 5000)
        self.assertEqual(kr.pad_place([BOARD], [], [inside, inside]), "")
        self.assertEqual(kr.pad_place([BOARD], [], [inside, over]), ACROSS)
        self.assertEqual(kr.pad_place([BOARD], [], [inside, out]), ACROSS)  # one layer's shape on, one off
        self.assertEqual(kr.pad_place([BOARD], [], [out, out]), OUTSIDE)
        self.assertEqual(kr.pad_place([BOARD], [], [[(5000, 5000)]]), "")       # a point
        self.assertEqual(kr.pad_place([BOARD], [], [[(20000, 5000)]]), ACROSS)  # a point on the edge
        self.assertEqual(kr.pad_place([BOARD], [], [[(19000, 5000), (21000, 5000)]]), ACROSS)  # a line across it

    def test_segment_distance(self):
        self.assertEqual(kr._seg_dist((0, 0), (10, 0), (5, -5), (5, 5)), 0.0)   # crossing
        self.assertEqual(kr._seg_dist((0, 0), (10, 0), (5, 0), (5, 5)), 0.0)    # touching at a point
        self.assertEqual(kr._seg_dist((0, 0), (10, 0), (0, 3), (10, 3)), 3.0)   # parallel
        self.assertEqual(kr._seg_dist((0, 0), (10, 0), (13, 4), (20, 4)), 5.0)  # end to end
        self.assertEqual(kr._seg_dist((0, 0), (0, 0), (3, 4), (3, 4)), 5.0)     # two points
        self.assertEqual(kr._seg_dist((0, 0), (10, 0), (2, 0), (8, 0)), 0.0)    # one lying on the other
        self.assertTrue(kr._in_ring((5, 5), box(0, 0, 10, 10)))
        self.assertFalse(kr._in_ring((15, 5), box(0, 0, 10, 10)))


# ---- KiCad's Python module, as far as these functions use it ----

class Chain:
    def __init__(self, pts):
        self.pts = pts

    def PointCount(self):
        return len(self.pts)

    def CPoint(self, i):
        return type("P", (), {"x": self.pts[i][0], "y": self.pts[i][1]})()


class PolySet:
    def __init__(self, outlines=None):
        self.outlines = outlines or []  # [(outer, [holes])]

    def OutlineCount(self):
        return len(self.outlines)

    def Outline(self, i):
        return Chain(self.outlines[i][0])

    def HoleCount(self, i):
        return len(self.outlines[i][1])

    def Hole(self, i, h):
        return Chain(self.outlines[i][1][h])


class Pad:
    def __init__(self, ref, number, net, shapes, netcode=None):
        """shapes: {layer: polygon}; net "" is an unconnected pad."""
        self.ref, self.number, self.net, self.shapes = ref, number, net, shapes
        self.netcode = (1 + sum(map(ord, net))) if net and netcode is None else (netcode or 0)
        self.asked = 0
        self.cluster = id(self)  # pads with the same cluster are joined by copper

    def GetNetCode(self):
        return self.netcode

    def SetNetCode(self, code):
        self.netcode = code

    def GetNetname(self):
        return self.net

    def GetNumber(self):
        return self.number

    def GetParentFootprint(self):
        return type("F", (), {"GetReference": lambda s: self.ref})() if self.ref is not None else None

    def GetPosition(self):
        pts = [p for poly in self.shapes.values() for p in poly]
        return type("P", (), {"x": pts[0][0] * 1000, "y": pts[0][1] * 1000})()

    def GetBoundingBox(self):
        pts = [p for poly in self.shapes.values() for p in poly]
        xs, ys = [p[0] for p in pts], [p[1] for p in pts]
        return type("B", (), {"GetLeft": lambda s: min(xs), "GetRight": lambda s: max(xs),
                              "GetTop": lambda s: min(ys), "GetBottom": lambda s: max(ys)})()

    def GetLayerSet(self):
        return type("L", (), {"CuStack": lambda s: list(self.shapes)})()

    def TransformShapeToPolygon(self, out, layer, clearance, error, where):
        self.asked += 1
        assert (clearance, error, where) == (0, kr.OFF_BOARD_ARC_NM, "outside")
        out.outlines.append((self.shapes[layer], []))


class Board:
    def __init__(self, pads, outline=((BOARD, []),), ok=True, layers=(0, 2), zones=()):
        self.pads, self.outline, self.ok, self.layers, self.zones = pads, list(outline), ok, layers, list(zones)
        self.built = 0

    def GetBoardPolygonOutlines(self, polys, infer):
        assert infer is False
        polys.outlines = list(self.outline)
        return self.ok

    def GetEnabledLayers(self):
        return type("S", (), {"Contains": lambda s, layer: layer in self.layers})()

    def GetPads(self):
        return self.pads

    def Zones(self):
        return self.zones

    def BuildConnectivity(self):
        self.built += 1

    def GetConnectivity(self):
        nets = {}  # a net's ratsnest: its pieces less one
        for p in self.pads:
            if p.netcode > 0:
                nets.setdefault(p.netcode, set()).add(p.cluster)
        return type("C", (), {"GetUnconnectedCount": lambda s, visible: sum(len(n) - 1 for n in nets.values())})()


class Pcbnew:
    ERROR_OUTSIDE = "outside"
    SHAPE_POLY_SET = PolySet

    def __init__(self, boards):
        self.boards, self.filled = boards, []

    def LoadBoard(self, path):
        board = self.boards[path]
        return board() if callable(board) else board

    def ZONE_FILLER(self, board):
        return type("Z", (), {"Fill": lambda s, zones: self.filled.append(len(zones))})()


def demo_pads():
    """Ten pads on three nets: A has two on the board and three off it; B is wholly off; C has one
    on the board, in a 10 x 20 board with a hole at (8..12, 3..7) thousands."""
    return [
        Pad("R1", "1", "A", {0: box(1000, 1000, 2000, 2000)}),
        Pad("R2", "1", "A", {0: box(15000, 1000, 16000, 2000), 2: box(15000, 1000, 16000, 2000)}),
        Pad("R3", "1", "A", {0: box(30000, 1000, 31000, 2000)}),          # outside
        Pad("R4", "1", "A", {0: box(19500, 4000, 20500, 5000)}),          # across the edge
        Pad("R5", "1", "A", {0: box(9500, 4500, 10500, 5500)}),           # in the hole
        Pad("R6", "1", "B", {0: box(40000, 1000, 41000, 2000)}),
        Pad("R6", "2", "B", {0: box(42000, 1000, 43000, 2000)}),
        Pad("R7", "1", "C", {0: box(5000, 8000, 6000, 9000)}),
        Pad("R7", "2", "C", {0: box(19000, 8000, 20000, 9000)}),          # touching the edge
        Pad("H1", "", "", {0: box(50000, 0, 51000, 1000)}),               # no net: not anyone's connection
    ]


HOLE = box(8000, 3000, 12000, 7000)


class KicadSide(unittest.TestCase):
    def setUp(self):
        self.saved = kr._pcbnew
        self.board = Board(demo_pads(), outline=[(BOARD, [HOLE])])
        self.fake = Pcbnew({"b.kicad_pcb": self.board})
        kr._pcbnew = lambda: self.fake

    def tearDown(self):
        kr._pcbnew = self.saved

    def test_outline_rings(self):
        self.assertEqual(kr.board_outline(self.fake, self.board), ([BOARD], [HOLE]))
        self.assertEqual(kr.board_outline(self.fake, Board([], ok=False)), ([], []))   # no closed outline
        self.assertEqual(kr.board_outline(self.fake, Board([], outline=[])), ([], []))

    def test_pads_off_the_board_are_named_with_the_reason(self):
        found = kr.off_board_pads(self.fake, self.board)
        self.assertEqual([(e["pad"], e["net"], e["why"]) for _, e in found],
                         [("R3-1", "A", OUTSIDE), ("R4-1", "A", ACROSS), ("R5-1", "A", CUT), ("R6-1", "B", OUTSIDE),
                          ("R6-2", "B", OUTSIDE), ("R7-2", "C", ACROSS)])
        self.assertEqual((found[0][1]["x_mm"], found[0][1]["y_mm"]), (30.0, 1.0))
        self.assertIs(found[0][0], self.board.pads[2])
        # A pad whose box is clear of every edge needs no polygon; the others are judged by shape.
        self.assertEqual([p.asked for p in self.board.pads], [0, 0, 0, 1, 1, 0, 0, 0, 1, 0])

    def test_a_pad_is_judged_by_its_shape_not_its_box(self):
        # A diamond whose box crosses the hole's corner while its copper stays clear of it.
        diamond = [(7000, 500), (8900, 2000), (7000, 3500), (5000, 2000)]
        clear = Pad("D1", "1", "A", {0: diamond})
        board = Board([clear], outline=[(BOARD, [HOLE])])
        self.assertEqual(kr.off_board_pads(self.fake, board), [])
        self.assertEqual(clear.asked, 1)
        # A layer the board does not have is not judged; one it has is.
        far = Pad("D2", "1", "A", {0: diamond, 4: box(19500, 0, 20500, 1000)})
        self.assertEqual(kr.off_board_pads(self.fake, Board([far], outline=[(BOARD, [HOLE])])), [])
        self.assertEqual([e["why"] for _, e in kr.off_board_pads(self.fake, Board([far], outline=[(BOARD, [HOLE])],
                                                                                 layers=(0, 4)))], [ACROSS])
        # A pad that belongs to no footprint still has a name.
        loose = Pad(None, "7", "A", {0: box(30000, 0, 31000, 1000)})
        self.assertEqual(kr.off_board_pads(self.fake, Board([loose]))[0][1]["pad"], "-7")

    def test_no_outline_no_pad_off_the_board(self):
        board = Board(demo_pads(), ok=False)
        self.fake.boards["n.kicad_pcb"] = board
        self.assertEqual(kr.off_board_pads(self.fake, board), [])
        self.assertEqual(kr.connection_counts("n.kicad_pcb"),
                         {"unconnected": 6, "unconnected_all": 6, "off_board_pads": [], "unconnected_source": "pcbnew"})
        self.assertEqual(board.built, 1)

    def test_counts_with_and_without_the_pads_off_the_board(self):
        counts = kr.connection_counts("b.kicad_pcb")
        # A: 5 pads, 2 on the board; B: 2 pads, none; C: 2 pads, 1.
        self.assertEqual((counts["unconnected_all"], counts["unconnected"]), (4 + 1 + 1, 1))
        self.assertEqual(len(counts["off_board_pads"]), 6)
        self.assertEqual(self.board.built, 2)
        self.assertEqual(self.fake.filled, [])
        # The pads were taken off their nets in the loaded copy only.
        self.assertEqual([p.netcode for p in self.board.pads if p.ref in ("R3", "R4", "R5", "R6")], [0, 0, 0, 0, 0])

    def test_unconnected_count_follows_the_rule_unless_asked_not_to(self):
        self.assertEqual(kr.unconnected_count("b.kicad_pcb"), 1)
        self.fake.boards["b.kicad_pcb"] = Board(demo_pads(), outline=[(BOARD, [HOLE])], zones=["z"])
        self.assertEqual(kr.unconnected_count("b.kicad_pcb", refill=True, off_board=False), 6)
        self.assertEqual(self.fake.filled, [1])

    def test_copper_to_a_pad_off_the_board_earns_nothing(self):
        """A router that also joins R2 to R3, which is off the board, scores as one that did not."""
        def made(joined):
            def load():
                pads = demo_pads()
                for i in joined:
                    pads[i].cluster = "copper"
                return Board(pads, outline=[(BOARD, [HOLE])])
            return load
        self.fake.boards.update({"s": made([]), "p": made([0, 1]), "g": made([0, 1, 2])})
        # KiCad's plain count pays for the copper run off the board; the benchmark's does not.
        self.assertEqual(kr.connection_counts("p")["unconnected_all"] - kr.connection_counts("g")["unconnected_all"], 1)
        score_p, off_p = kr.scored("s", "p", False, False)
        score_g, off_g = kr.scored("s", "g", False, False)
        self.assertEqual(score_p, score_g)
        self.assertEqual(score_p, {"connections": 1, "routed": 1, "unconnected": 0, "percent": 100.0, "off_board": 5,
                                   "count_method": {"connections": "pcbnew", "unconnected": "pcbnew"}})
        self.assertEqual((off_p["connections"], off_g["connections"]), (5, 5))
        self.assertEqual(len(off_p["pads"]), 6)
        self.assertNotIn("router_agrees", off_p)  # no router report: nothing to compare with
        # A report from the router is compared with KiCad's pads.
        names = [e["pad"] for e in off_p["pads"]]
        _, off = kr.scored("s", "p", False, False, {"off_board_pads": [{"pad": n} for n in names]})
        self.assertEqual(off["router_agrees"], True)
        _, off = kr.scored("s", "p", True, True, {"off_board_pads": [{"pad": n} for n in names[1:]]})
        self.assertEqual((off["router_agrees"], off["only_kicad"]), (False, ["R3-1"]))


class Scoring(unittest.TestCase):
    def test_score_carries_what_was_left_out(self):
        self.assertEqual(kr.score(160, 0, off_board=40),
                         {"connections": 160, "routed": 160, "unconnected": 0, "percent": 100.0, "off_board": 40})
        self.assertEqual(kr.score(10, 3, off_board=0)["off_board"], 0)  # the field marks the new count, also at 0
        self.assertNotIn("off_board", kr.score(10, 3))                  # counted the old way
        self.assertEqual(kr.score(0, 0, off_board=2), {"connections": 0, "routed": 0, "unconnected": 0,
                                                        "percent": 100.0, "off_board": 2})

    def test_agreement_between_kicad_and_the_router(self):
        ours = [{"pad": "R3-1"}, {"pad": "U1-MP"}, {"pad": "U1-MP"}, {"pad": "J-2-4"}]
        same = {"off_board_pads": [{"pad": "U1-MP@1"}, {"pad": "J-2-4"}, {"pad": "R3-1"}, {"pad": "U1-MP"}]}
        self.assertEqual(kr.off_board_agreement(ours, same), {"router_agrees": True, "only_kicad": [], "only_router": []})
        differ = {"off_board_pads": [{"pad": "R3-1"}, {"pad": "R9-2"}, {"pad": "U1-MP"}]}
        self.assertEqual(kr.off_board_agreement(ours, differ),
                         {"router_agrees": False, "only_kicad": ["J-2-4", "U1-MP"], "only_router": ["R9-2"]})
        self.assertEqual(kr.off_board_agreement([], {"off_board_pads": []})["router_agrees"], True)
        self.assertFalse(kr.off_board_agreement([], {"off_board_pads": [{"pad": "X-1"}]})["router_agrees"])
        # Another router, or a hyperroute from before the rule: nothing to compare.
        self.assertIsNone(kr.off_board_agreement(ours, None))
        self.assertIsNone(kr.off_board_agreement(ours, {"connections": 3}))
        self.assertEqual(kr._pad_key("U1-MP@2"), "U1-MP")
        self.assertEqual(kr._pad_key("TA-101-1"), "TA-101-1")
        self.assertEqual(kr._pad_key("odd"), "-odd")

    def test_summary_says_what_was_not_counted(self):
        report = {"connections_routed": 160, "connections": 160, "nets_complete": 63, "nets_to_route": 63, "seconds": 2.5,
                  "connections_off_board": 40, "off_board_pads": [{"pad": "C%d-1" % i} for i in range(14)]}
        text = kr.summary(report)
        self.assertIn("Routed 160 of 160 connections (63 of 63 nets complete) in 2.5 s.", text)
        self.assertIn("Not counted: 40 connections to 14 pads off the board (not wholly inside the outline): "
                      "C0-1, C1-1,", text)
        self.assertIn("C11-1, ... and 2 more.", text)
        self.assertNotIn("C12-1", text)
        few = kr.summary(dict(report, off_board_pads=[{"pad": "X-1"}], connections_off_board=1))
        self.assertIn("Not counted: 1 connections to 1 pads off the board (not wholly inside the outline): X-1.", few)
        # A pad off the board on a net that was not routed anyway: named, with 0 left out.
        self.assertIn("Not counted: 0 connections to 1 pads", kr.summary(dict(report, off_board_pads=[{"pad": "X-1"}],
                                                                             connections_off_board=0)))
        for quiet in (dict(report, off_board_pads=[], connections_off_board=0),
                      {k: v for k, v in report.items() if "off_board" not in k}):
            self.assertNotIn("Not counted", kr.summary(quiet))

    def test_the_command_line_lists_them(self):
        saved = kr.connection_counts
        kr.connection_counts = lambda path, refill=False, reader=None: {"unconnected": 1, "unconnected_all": 6, "off_board_pads": [path]}
        out = io.StringIO()
        try:
            with contextlib.redirect_stdout(out):
                self.assertEqual(kr.main(["kicad_roundtrip.py", "off-board", "b.kicad_pcb"]), 0)
        finally:
            kr.connection_counts = saved
        self.assertEqual(json.loads(out.getvalue()), {"unconnected": 1, "unconnected_all": 6, "off_board_pads": ["b.kicad_pcb"]})
        self.assertIn("off-board BOARD", kr.__doc__)


FAKE_ROUTER = """import json, sys
dsn, ses, report = sys.argv[1], sys.argv[2], sys.argv[3]
open(ses, "w").write("(session x)")
if report != "none":
    json.dump({"connections": 1, "connections_routed": 1, "connections_off_board": 2, "expansions": 5,
               "off_board_pads": [{"pad": p} for p in sys.argv[4:]]}, open(report, "w"))
"""


class Pipeline(unittest.TestCase):
    """kicad_roundtrip.run and rescore with KiCad stubbed out: what a row carries."""

    NAMES = ("prepare", "drc", "import_ses", "copper_stats", "project_rules", "connection_counts", "class_width_issues",
             "original_routing", "router_command")

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        d = self.tmp.name
        self.script = os.path.join(d, "fake_router.py")
        with open(self.script, "w") as f:
            f.write(FAKE_ROUTER)
        self.saved = {n: getattr(kr, n) for n in self.NAMES}
        self.out = os.path.join(d, "out")
        self.asked = []

        def prepare(board, outdir, keep_pours=False, reader=None):
            os.makedirs(outdir, exist_ok=True)
            stripped, dsn = os.path.join(outdir, "b.kicad_pcb"), os.path.join(outdir, "b.dsn")
            for path in (stripped, dsn):
                open(path, "w").close()
            return stripped, dsn

        def drc(path, report=None, refill=False):
            routed = path.endswith(".routed.kicad_pcb")
            return {"unconnected": 0, "signatures": [], "violations": 0,
                    "report": path[:-len(".kicad_pcb")] + (".drc.json" if routed else ".unrouted.drc.json")}

        def connection_counts(path, refill=False, reader=None):
            self.asked.append((os.path.basename(path), refill))
            pads = [{"pad": "X-1", "net": "N", "why": OUTSIDE}, {"pad": "U1-MP", "net": "N", "why": ACROSS}]
            every = 0 if path.endswith(".routed.kicad_pcb") else 3
            # the routed board still shows the two connections to the pads off the board open
            return {"unconnected": 0 if path.endswith(".routed.kicad_pcb") else 1,
                    "unconnected_all": every + (2 if path.endswith(".routed.kicad_pcb") else 0), "off_board_pads": pads,
                    "unconnected_source": "kicad-cli" if path.endswith(".routed.kicad_pcb") else "geometry"}

        kr.prepare, kr.drc, kr.connection_counts = prepare, drc, connection_counts
        kr.import_ses = lambda b, s, o, reader=None: open(o, "w").close() or o
        kr.copper_stats = lambda p, reader=None: {"tracks": 1, "track_mm": 2.0, "vias": 3}
        kr.class_width_issues = lambda p, reader=None: []
        kr.project_rules = lambda b: []
        kr.original_routing = lambda p, reader=None: None

    def tearDown(self):
        for n, f in self.saved.items():
            setattr(kr, n, f)
        self.tmp.cleanup()

    def as_hyperroute(self, pads):
        """Have `run` take the fake for hyperroute, which writes a report naming `pads`."""
        def command(router, dsn, ses, report, rules_args, router_args, pcb=None, pcb_out=None):
            return "hyperroute", [sys.executable, self.script, dsn, ses, report] + pads
        kr.router_command = command

    def test_another_router_is_scored_by_the_same_count(self):
        r = kr.run("/boards/b.kicad_pcb", self.out, f"{sys.executable} {self.script} {{dsn}} {{ses}} none", [])
        self.assertEqual(r["score"], {"connections": 1, "routed": 1, "unconnected": 0, "percent": 100.0, "off_board": 2,
                                      "count_method": {"connections": "geometry", "unconnected": "kicad-cli"}})
        self.assertEqual(r["off_board"]["connections"], 2)
        self.assertEqual([p["pad"] for p in r["off_board"]["pads"]], ["X-1", "U1-MP"])
        self.assertNotIn("router_agrees", r["off_board"])
        self.assertNotIn("router", r)
        self.assertEqual(self.asked, [("b.kicad_pcb", False), ("b.routed.kicad_pcb", True)])

    def test_hyperroute_is_checked_against_kicad(self):
        self.as_hyperroute(["U1-MP@1", "X-1"])
        r = kr.run("/boards/b.kicad_pcb", self.out, "build/hyperroute", [], keep_pours=False)
        self.assertEqual(r["router_kind"], "hyperroute")
        self.assertEqual(r["off_board"]["router_agrees"], True)
        self.assertEqual(r["router"]["connections_off_board"], 2)
        self.as_hyperroute(["X-1", "R9-2"])
        r = kr.run("/boards/b.kicad_pcb", self.out, "build/hyperroute", [])
        self.assertEqual((r["off_board"]["router_agrees"], r["off_board"]["only_kicad"], r["off_board"]["only_router"]),
                         (False, ["U1-MP"], ["R9-2"]))
        self.assertEqual(r["score"]["off_board"], 2)  # the count is KiCad's either way

    def test_rescore_gives_old_rows_the_new_count(self):
        self.as_hyperroute(["X-1", "U1-MP"])
        r = kr.run("/boards/b.kicad_pcb", self.out, "build/hyperroute", [])
        old = dict(r, score={"connections": 3, "routed": 1, "unconnected": 2, "percent": 33.33})  # as filed before the rule
        del old["off_board"]
        self.asked.clear()
        new = kr.rescore([old, {"board": "no boards kept"}])
        self.assertEqual(new[0]["score"], r["score"])
        self.assertEqual(new[0]["off_board"]["router_agrees"], True)
        self.assertEqual(new[1], {"board": "no boards kept"})
        self.assertEqual(self.asked, [("b.kicad_pcb", False), ("b.routed.kicad_pcb", True)])


def _clean_drc_report():
    return {
        "coordinate_units": "mm",
        "included_severities": ["error", "warning"],
        "violations": [],
        "unconnected_items": [],
    }


def row(board, routed, conns, off=None, label="hyperroute", **extra):
    score = {"routed": routed, "connections": conns, "percent": 100.0 * routed / conns if conns else 100.0,
             "unconnected": conns - routed}
    if off is not None:
        score["off_board"] = off
    clean = {"physical_report": _clean_drc_report(), "violations": 0, "signatures": []}
    return dict({"board": board, "label": label, "score": score, "route_seconds": 1.5, "new_violations": [],
                 "unrouted_baseline": clean, "drc": clean,
                 "copper": {"vias": 4, "track_mm": 9.5}}, **extra)


class BenchTables(unittest.TestCase):
    def test_a_count_that_left_something_out_says_so(self):
        rows = [row("multichannel", 160, 160, off=40), row("ecc83", 20, 20, off=0), row("old", 7, 9)]
        text = bench.table(rows)
        self.assertIn("| multichannel | hyperroute | 160/160 (40 off-board not counted) | 100.0 |", text)
        self.assertIn("| ecc83 | hyperroute | 20/20 | 100.0 |", text)
        self.assertIn("| old | hyperroute | 7/9 |", text)
        self.assertIn("| hyperroute | 3/3 | 187/189 (98.9%), 40 off-board not counted | 4.5 | 0 |", text)
        self.assertIn("Off-board: a connection to a pad that is not wholly inside the board outline is not counted", text)
        # Never "160/160" bare for that board, anywhere in the output.
        for line in text.splitlines():
            if "160/160" in line:
                self.assertIn("off-board not counted", line)

    def test_nothing_left_out_nothing_added(self):
        text = bench.table([row("a", 9, 10, off=0), row("b", 5, 5)])
        self.assertNotIn("off-board", text.lower())
        self.assertIn("| hyperroute | 2/2 | 14/15 (93.3%) | 3.0 | 0 |", text)

    def test_every_router_is_shown_against_the_same_count(self):
        rows = [row("m", 160, 160, off=40), row("m", 160, 160, off=40, label="fr"),
                {"board": "m", "label": "slow", "error": "timeout", "route_seconds": 9.0}]
        text = bench.table(rows)
        self.assertIn("| m | fr | 160/160 (40 off-board not counted) |", text)
        self.assertIn("| fr | 1/1 | 160/160 (100.0%), 40 off-board not counted |", text)
        # a router with no result there is still measured against the board's count, and says what it left out
        self.assertIn("| slow | 0/1 | 0/160 (0.0%), 40 off-board not counted |", text)

    def test_a_disagreement_is_shown(self):
        bad = row("m", 160, 160, off=40, off_board={"router_agrees": False, "only_kicad": ["R1-1"], "only_router": []})
        text = bench.table([bad])
        self.assertIn("160/160 (40 off-board not counted) (the router's off-board pads differ from KiCad's)", text)
        self.assertIn("the regression gate fails on it", text)
        ok = row("m", 160, 160, off=40, off_board={"router_agrees": True})
        self.assertNotIn("differ", bench.table([ok]))

    def test_cells(self):
        self.assertEqual(bench.routed_cell(row("m", 160, 160, off=40)), "160/160 (40 off-board not counted)")
        self.assertEqual(bench.routed_cell(row("m", 3, 4)), "3/4")
        self.assertEqual(bench.routed_cell({"board": "x"}), "/")
        self.assertEqual(bench.off_board_count({"score": None}), 0)
        sweep = bench.sweep_table([dict(row("m", 160, 160, off=40), threads=1, sweep_router="hyperroute",
                                        router={"seconds": 2.0, "expansions": 7})])
        self.assertIn("| 7 | 160/160 (40 off-board not counted) |", sweep)


class History(unittest.TestCase):
    def test_a_record_keeps_the_field_and_an_old_row_has_none(self):
        new = bh.condense(row("multichannel_mixer-unrouted", 160, 160, off=40))
        self.assertEqual((new["routed"], new["connections"], new["off_board"], new["measure"]), (160, 160, 40, "kicad"))
        self.assertEqual(bh.condense(row("ecc83-pp", 20, 20, off=0))["off_board"], 0)
        self.assertNotIn("off_board", bh.condense(row("ecc83-pp", 20, 20)))
        # a row with no KiCad score: the router's own count, and what it left out
        own = bh.condense({"board": "b", "router": {"connections_routed": 3, "connections": 3, "connections_off_board": 2,
                                                    "seconds": 1.0}})
        self.assertEqual((own["routed"], own["connections"], own["off_board"], own["measure"]), (3, 3, 2, "router"))
        self.assertNotIn("off_board", bh.condense({"board": "b", "router": {"connections_routed": 3, "connections": 4}}))

    def test_cells(self):
        self.assertEqual(bh.cell({"routed": 160, "connections": 160, "off_board": 40}), "160/160 (40 off-board)")
        self.assertEqual(bh.cell({"routed": 160, "connections": 200}), "160/200")            # recorded before the rule
        self.assertEqual(bh.cell({"routed": 20, "connections": 20, "off_board": 0}), "20/20")
        self.assertEqual(bh.cell({"routed": 160, "connections": 160, "off_board": 40, "new_violations": 2}),
                         "160/160 (40 off-board) ⚠2")
        self.assertEqual((bh.off_board(None), bh.off_board({}), bh.off_text(0), bh.off_text(3)), (0, 0, "", " (3 off-board)"))

    def entry(self, label, rows, others=None):
        routers = {"hyperroute": rows}
        routers.update(others or {})
        return {"label": label, "date": "2026-11-22", "commit": "abcdef0123", "machine": "m", "kicad": "10.0.8",
                "routers": routers}

    def test_the_page_shows_both_counts_and_explains_them(self):
        mc = "multichannel_mixer-unrouted"
        old = self.entry("0001", [{"board": mc, "routed": 160, "connections": 200, "seconds": 2.0, "new_violations": 0},
                                  {"board": "ecc83-pp", "routed": 20, "connections": 20, "seconds": 0.1, "new_violations": 0}])
        new = self.entry("0002", [{"board": mc, "routed": 160, "connections": 160, "off_board": 40, "seconds": 2.0,
                                   "new_violations": 0},
                                  {"board": "ecc83-pp", "routed": 20, "connections": 20, "off_board": 0, "seconds": 0.1,
                                   "new_violations": 0}],
                         others={"fr": [{"board": mc, "routed": 160, "connections": 160, "off_board": 40, "seconds": 9.0,
                                         "new_violations": 3},
                                        {"board": "ecc83-pp", "error": "timeout", "seconds": 1200.0}]})
        page = bh.render([old, new])
        self.assertIn("**Pads off the board (plan item 36, Lee 2026-11-22).**", page)
        self.assertIn("**Records filed before the rule counted every pad and were not rewritten:**", page)
        self.assertIn("cannot be", page)
        # by version: the old record as filed, the new one with what it left out, in the cell and the total
        self.assertRegex(page, r"\| 0001 \| 2026-11-22 \| abcdef0 \|.*\| 160/200 \|.*\| 180/220 \|")
        self.assertRegex(page, r"\| 0002 \| 2026-11-22 \| abcdef0 \|.*\| 160/160 \(40 off-board\) \|.*\| 180/180 \(40 off-board\) \|")
        # the comparison with other routers, the failed board counted against the same connections
        self.assertRegex(page, r"\| fr \|.*\| 160/160 \(40 off-board\) ⚠3 \|.*\| 160/180 \(40 off-board\) \(88\.9%\), 1 without a result \|")
        # the tables per version
        self.assertIn("| multichannel | 160/160 (40 off-board) | 100.0 | = |", page)
        self.assertIn("| **total** | **180/180** (40 off-board) | 100.0 |", page)
        self.assertIn("| multichannel | 160/200 | 80.0 |", page)
        self.assertIn("| **total** | **180/220** | 81.8 |", page)
        for line in page.splitlines():  # never complete without the excluded count beside it
            if "160/160" in line and "`160/160 (40 off-board)`" not in line and "reads 160/200" not in line \
                    and "(40 off-board) in a record" not in line:
                self.assertIn("160/160 (40 off-board)", line)

    def test_a_series_shows_it_too(self):
        mc = "multichannel_mixer-unrouted"
        run = self.entry("pc/0005", [{"board": mc, "routed": 160, "connections": 160, "off_board": 40, "seconds": 1.0,
                                      "new_violations": 0}])
        text = "\n".join(bh.series_section("pc", [run]))
        self.assertIn("| 160/160 (40 off-board) | – | – | – | – | 160/160 (40 off-board) | 1.0 |", text)
        self.assertIn("| **total** | **160/160** (40 off-board) | 100.0 |", text)

    def test_the_committed_page_is_the_generated_one(self):
        with open(bh.PAGE, encoding="utf-8") as f:
            page = f.read()
        self.assertEqual(page, bh.report())
        self.assertIn("Pads off the board (plan item 36", page)


class Gate(unittest.TestCase):
    BASE = {"m": {"routed": 160, "kicad": 160, "expansions": 100, "seconds": 2.0}}

    def result(self, **off_board):
        clean = {"physical_report": _clean_drc_report(), "violations": 0, "signatures": []}
        return {"board": "m", "score": {"routed": 160, "connections": 160, "off_board": 40}, "route_seconds": 1.0,
                "unrouted_baseline": clean, "drc": clean,
                "router": {"connections_routed": 160, "connections": 160, "connections_off_board": 40, "expansions": 100,
                           "seconds": 1.0}, "off_board": dict({"connections": 40, "pads": []}, **off_board)}

    def test_the_floors_are_routed_counts_and_do_not_move(self):
        self.assertEqual(ci_regression.check([self.result(router_agrees=True)], self.BASE), [])
        self.assertEqual(ci_regression.check([self.result()], self.BASE), [])  # a row with nothing to compare
        self.assertEqual(ci_regression.FULL_BASELINES["multichannel_mixer-unrouted"]["routed"], 160)
        self.assertEqual(ci_regression.FULL_BASELINES["multichannel_mixer-unrouted"]["kicad"], 160)

    def test_a_disagreement_on_the_pads_fails(self):
        bad = self.result(router_agrees=False, only_kicad=["R1-1"], only_router=["R2-2", "R3-1"])
        fails = ci_regression.check([bad], self.BASE)
        self.assertEqual(len(fails), 1)
        self.assertIn("m: the router and KiCad disagree on the pads off the board", fails[0])
        self.assertIn("R1-1", fails[0])
        self.assertIn("R2-2", fails[0])
        # also on a board that has no baseline
        self.assertEqual(len(ci_regression.check([dict(bad, board="other")], {})), 1)

    def test_the_run_prints_what_was_left_out(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "r.json")
            plain = dict(self.result(), board="p")
            plain["router"] = dict(plain["router"], connections_off_board=0)
            with open(path, "w") as f:
                json.dump([self.result(router_agrees=True), plain], f)
            saved = ci_regression.BASELINE_SETS["default"]
            ci_regression.BASELINE_SETS["default"] = self.BASE
            out = io.StringIO()
            try:
                with contextlib.redirect_stdout(out):
                    code = ci_regression.main(["ci_regression.py", path])
            finally:
                ci_regression.BASELINE_SETS["default"] = saved
        self.assertEqual(code, 0)
        self.assertIn("routed 160/160 (40 off the board, not counted), new violations 0", out.getvalue())
        self.assertRegex(out.getvalue(), r"p +routed 160/160, new violations 0")


# ---- With KiCad and a router: the two sides name the same pads ----

ROUTER = os.environ.get("KR_ROUTER", "")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def live_missing(have_kicad, router):
    """Why the live cases can't run here, or None."""
    if not have_kicad:
        return "KiCad's pcbnew module can't be imported"
    if not router or not os.path.exists(router):
        return "KR_ROUTER is not set to a router binary"
    return None


class LiveGuard(unittest.TestCase):
    def test_missing_reasons(self):
        self.assertEqual(live_missing(False, __file__), "KiCad's pcbnew module can't be imported")
        self.assertEqual(live_missing(True, ""), "KR_ROUTER is not set to a router binary")
        self.assertEqual(live_missing(True, os.path.join(HERE, "nope")), "KR_ROUTER is not set to a router binary")
        self.assertIsNone(live_missing(True, __file__))


def mm(v):
    return pcbnew.FromMM(v)


def make_board(path, pads, second_outline=False):
    """A 50 x 40 mm board at (100, 100) mm with a square cut-out at (110..120, 110..120) and a
    round one of radius 3 mm at (135, 125); `pads` is [(ref, net, x, y, kind)], kind "smd" (a
    1 x 1 mm rectangle on the front) or "tht" (a 1.6 mm round through-hole pad)."""
    board = pcbnew.BOARD()

    def edge(a, b):
        s = pcbnew.PCB_SHAPE(board)
        s.SetShape(pcbnew.SHAPE_T_SEGMENT)
        s.SetLayer(pcbnew.Edge_Cuts)
        s.SetStart(pcbnew.VECTOR2I(mm(a[0]), mm(a[1])))
        s.SetEnd(pcbnew.VECTOR2I(mm(b[0]), mm(b[1])))
        board.Add(s)

    def rect(x0, y0, x1, y1):
        corners = [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
        for i in range(4):
            edge(corners[i], corners[(i + 1) % 4])

    rect(100, 100, 150, 140)
    rect(110, 110, 120, 120)
    hole = pcbnew.PCB_SHAPE(board)
    hole.SetShape(pcbnew.SHAPE_T_CIRCLE)
    hole.SetLayer(pcbnew.Edge_Cuts)
    hole.SetCenter(pcbnew.VECTOR2I(mm(135), mm(125)))
    hole.SetEnd(pcbnew.VECTOR2I(mm(138), mm(125)))
    board.Add(hole)
    if second_outline:
        rect(160, 100, 180, 120)
    nets = {}
    for ref, net, x, y, kind in pads:
        if net not in nets:
            nets[net] = pcbnew.NETINFO_ITEM(board, net)
            board.Add(nets[net])
        fp = pcbnew.FOOTPRINT(board)
        fp.SetReference(ref)
        fp.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
        pad = pcbnew.PAD(fp)
        pad.SetNumber("1")
        if kind == "smd":
            pad.SetAttribute(pcbnew.PAD_ATTRIB_SMD)
            pad.SetShape(pcbnew.F_Cu, pcbnew.PAD_SHAPE_RECT)
            pad.SetSize(pcbnew.F_Cu, pcbnew.VECTOR2I(mm(1), mm(1)))
            pad.SetLayerSet(pcbnew.PAD.SMDMask())
        else:
            pad.SetAttribute(pcbnew.PAD_ATTRIB_PTH)
            pad.SetShape(pcbnew.F_Cu, pcbnew.PAD_SHAPE_CIRCLE)
            pad.SetSize(pcbnew.F_Cu, pcbnew.VECTOR2I(mm(1.6), mm(1.6)))
            pad.SetDrillSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8)))
            pad.SetLayerSet(pcbnew.PAD.PTHMask())
        pad.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
        pad.SetNet(nets[net])
        fp.Add(pad)
        board.Add(fp)
    pcbnew.SaveBoard(path, board)
    return path


# ref, net, x, y, kind, and why it is off the board ("" = on it)
LIVE_PADS = [
    ("A", "N1", 125.0, 105.0, "smd", ""),
    ("B", "N1", 140.0, 135.0, "tht", ""),
    ("C", "N1", 170.0, 130.0, "smd", OUTSIDE),
    ("D", "N1", 100.3, 125.0, "smd", ACROSS),     # its centre is inside the outline
    ("E", "N1", 100.5, 135.0, "smd", ACROSS),     # one side exactly on the outline
    ("F", "N2", 115.0, 115.0, "tht", CUT),        # in the square cut-out
    ("G", "N2", 120.0, 112.0, "smd", CUT),        # across its edge
    ("H", "N2", 135.0, 125.0, "smd", CUT),        # in the round one
    ("I", "N2", 135.0, 129.0, "tht", ""),         # 0.2 mm clear of the round cut-out
    ("J", "N4", 149.19, 110.0, "tht", ""),        # 10 um inside the outline
    ("K", "N4", 149.2, 120.0, "tht", ACROSS),     # touching it
    ("L", "N3", 170.0, 110.0, "smd", OUTSIDE),    # a net with nothing on the board
    ("M", "N3", 175.0, 110.0, "smd", OUTSIDE),
]


class Live(unittest.TestCase):
    def setUp(self):
        why = live_missing(HAVE_KICAD, ROUTER)
        if why:
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but the live cases can't run: " + why)
            self.skipTest(why)
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.board = make_board(os.path.join(self.tmp.name, "offboard.kicad_pcb"), [p[:5] for p in LIVE_PADS])
        self.expected = sorted((p[0] + "-1", p[5]) for p in LIVE_PADS if p[5])

    def test_kicad_names_the_pads_and_counts_without_them(self):
        counts = kr.connection_counts(self.board)
        self.assertEqual(sorted((p["pad"], p["why"]) for p in counts["off_board_pads"]), self.expected)
        # N1: 5 pads, 2 on the board; N2: 4 pads, 1 on it; N3: 2 pads, none; N4: 2 pads, 1. Only N1
        # has anything to route: the pads beside an edge are judged, and nothing is run to them.
        self.assertEqual((counts["unconnected_all"], counts["unconnected"]), (4 + 3 + 1 + 1, 1))
        self.assertEqual(kr.unconnected_count(self.board), 1)
        self.assertEqual(kr.unconnected_count(self.board, off_board=False), 9)

    def test_the_router_and_kicad_agree_and_the_board_scores_complete(self):
        r = kr.run(self.board, os.path.join(self.tmp.name, "out"), ROUTER, [])
        self.assertNotIn("error", r, r.get("router_stderr"))
        report = r["router"]
        self.assertEqual(sorted((p["pad"], p["why"]) for p in report["off_board_pads"]), self.expected)
        self.assertEqual(r["off_board"]["router_agrees"], True, r["off_board"])
        self.assertEqual((report["connections"], report["connections_routed"], report["connections_off_board"]), (1, 1, 8))
        self.assertEqual(r["router_exit"], 0)  # every pad on the board is joined: complete
        self.assertEqual(r["score"], {"connections": 1, "routed": 1, "unconnected": 0, "percent": 100.0, "off_board": 8,
                                      "count_method": {"connections": "pcbnew", "unconnected": "pcbnew"}})
        self.assertEqual(r["off_board"]["connections"], 8)
        self.assertEqual(r["new_violations"], [])
        self.assertEqual(bench.routed_cell(r), "1/1 (8 off-board not counted)")
        self.assertIn("Not counted: 8 connections to 9 pads off the board", kr.summary(report))

        # Copper another router might run to a pad off the board earns nothing: join B to C.
        routed = os.path.join(self.tmp.name, "out", "offboard.routed.kicad_pcb")
        board = pcbnew.LoadBoard(routed)
        track = pcbnew.PCB_TRACK(board)
        track.SetStart(pcbnew.VECTOR2I(mm(140), mm(135)))
        track.SetEnd(pcbnew.VECTOR2I(mm(170), mm(130)))
        track.SetWidth(mm(0.25))
        track.SetLayer(pcbnew.F_Cu)
        track.SetNet(board.FindNet("N1"))
        board.Add(track)
        greedy = os.path.join(self.tmp.name, "greedy.kicad_pcb")
        pcbnew.SaveBoard(greedy, board)
        before, after = kr.connection_counts(routed), kr.connection_counts(greedy)
        self.assertEqual(before["unconnected_all"] - after["unconnected_all"], 1)  # KiCad's plain count pays for it
        self.assertEqual((before["unconnected"], after["unconnected"]), (0, 0))    # the benchmark's does not

    def test_explained_round_trip_writes_the_off_board_edges_separately(self):
        folder = os.path.join(self.tmp.name, "explained")
        row = kr.run(self.board, folder, ROUTER, ["--explain-unrouted"])
        self.assertEqual(row["gap_counts"], {"off-board": 8})
        self.assertEqual(row["gap_excluded"], 8)
        with open(os.path.join(folder, "offboard.gaps.json"), encoding="utf-8") as source:
            detail = json.load(source)
        self.assertEqual(len(detail["connections"]), 8)
        self.assertEqual(detail["router_open"], 0)
        self.assertEqual(detail["kicad_on_board_open"], 0)

    def test_two_outlines_in_one_file(self):
        """A second board beside the first: pads on it are on a board; KiCad's DSN carries both."""
        pads = [("A", "N1", 125.0, 105.0, "smd"), ("B", "N1", 140.0, 135.0, "tht"), ("C", "N1", 170.0, 110.0, "smd"),
                ("D", "N1", 155.0, 110.0, "smd"), ("E", "N1", 160.2, 115.0, "smd")]
        board = make_board(os.path.join(self.tmp.name, "two.kicad_pcb"), pads, second_outline=True)
        counts = kr.connection_counts(board)
        self.assertEqual(sorted((p["pad"], p["why"]) for p in counts["off_board_pads"]), [("D-1", OUTSIDE), ("E-1", ACROSS)])
        r = kr.run(board, os.path.join(self.tmp.name, "out2"), ROUTER, [])
        self.assertNotIn("error", r, r.get("router_stderr"))
        self.assertEqual(r["off_board"]["router_agrees"], True, r["off_board"])
        self.assertEqual(r["score"]["off_board"], 2)
        self.assertEqual(r["score"]["connections"], 2)


if __name__ == "__main__":
    unittest.main()
