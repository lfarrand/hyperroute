# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""tools/tscircuit_bridge.py: a DSN as SimpleRouteJson, the router's traces as a session."""
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import tscircuit_bridge as tb  # noqa: E402
from session_copper import tree  # noqa: E402

DSN = r'''(pcb "b.dsn"
  (parser (string_quote ") (space_in_quoted_tokens on))
  (resolution um 10)
  (unit um)
  (structure
    (layer F.Cu (type signal))
    (layer B.Cu (type signal))
    (boundary (path pcb 0  0 0  20000 0  20000 -10000  0 -10000  0 0))
    (keepout "" (polygon F.Cu 0  9000 -4000  11000 -4000  11000 -6000  9000 -6000))
    (via "Via[0-1]_600:300_um")
    (rule (width 200) (clearance 150) (clearance 50 (type smd_smd)))
  )
  (placement
    (component R
      (place R1 2000 -5000 front 0)
      (place R2 18000 -5000 back 90)
    )
    (component TH (place J1 10000 -2000 front 0))
    (component GONE (place X1 0 0 front 0))
    (component R (place R9))
  )
  (library
    (image R
      (pin Rect 1 -500 0)
      (pin Oval (rotate 90) 2 500 0)
      (keepout "" (circle F.Cu 200 0 0))
      (via_keepout "" (circle F.Cu 200 0 0))
    )
    (image TH (pin Round 1 0 0))
    (padstack Rect (shape (rect F.Cu -300 -200 300 200)) (attach off))
    (padstack Oval (shape (path F.Cu 400 -100 0 100 0)) (shape (arc F.Cu 1 2 3)) (attach off))
    (padstack Round (shape (circle F.Cu 1000)) (shape (circle B.Cu 1000)) (attach off))
    (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off))
  )
  (network
    (net A (pins R1-1 R2-1 J1-1))
    (net "N (b)" (pins R1-2 R2-2))
    (net LONE (pins R9-1))
    (net GHOST (pins Z1-1 Z1-2))
    (class wide "N (b)" (circuit (use_via "Via[0-1]_600:300_um")) (rule (width 500) (clearance 150)))
  )
  (wiring)
)
'''


class Reading(unittest.TestCase):
    def test_layers_and_shapes(self):
        self.assertEqual(tb.srj_layers(1), ["top"])
        self.assertEqual(tb.srj_layers(2), ["top", "bottom"])
        self.assertEqual(tb.srj_layers(4), ["top", "inner1", "inner2", "bottom"])
        self.assertEqual(tb.shape_box(["circle", "F.Cu", "1000"]), ("F.Cu", -500, -500, 500, 500))
        self.assertEqual(tb.shape_box(["circle", "F.Cu", "1000", "100", "-100"]), ("F.Cu", -400, -600, 600, 400))
        self.assertEqual(tb.shape_box(["rect", "F.Cu", "300", "200", "-300", "-200"]), ("F.Cu", -300, -200, 300, 200))
        self.assertEqual(tb.shape_box(["path", "F.Cu", "400", "-100", "0", "100", "0"]), ("F.Cu", -300, -200, 300, 200))
        self.assertEqual(tb.shape_box(["polygon", "B.Cu", "0", "0", "0", "10", "0", "10", "5"]), ("B.Cu", 0, 0, 10, 5))
        for unknown in (["arc", "F.Cu", "1", "2"], ["circle", "F.Cu"], ["rect", "F.Cu", "1"], ["path", "F.Cu", "1", "2"],
                        ["polygon", "F.Cu", "0", "x", "1"]):
            self.assertIsNone(tb.shape_box(unknown), unknown)
        self.assertEqual(tb.numbers(["1", "2.5", ["x"], "3"]), [1.0, 2.5])

    def test_placement_is_mirror_then_turn_then_move(self):
        x, y = tb.place_point(1, 0, 90, False, 10, 20)
        self.assertAlmostEqual(x, 10)
        self.assertAlmostEqual(y, 21)
        x, y = tb.place_point(1, 0, 90, True, 10, 20)   # the back side mirrors x first
        self.assertAlmostEqual(x, 10)
        self.assertAlmostEqual(y, 19)
        box = tb.placed_box(("F.Cu", -3, -2, 3, 2), (5, 0, 90), (100, 100, 0, False))
        for got, want in zip(box, (103, 97, 107, 103)):  # the pin's own quarter turn swaps its sides
            self.assertAlmostEqual(got, want)

    def test_read_dsn(self):
        b = tb.read_dsn(DSN)
        self.assertEqual(b["layers"], ["F.Cu", "B.Cu"])
        self.assertEqual((b["width"], b["clearance"], b["resolution"]), (200.0, 150.0, 10.0))
        self.assertEqual(b["widths"], {"N (b)": 500.0})   # the class's own name is not a net
        self.assertEqual((b["via"], b["via_pad"], b["via_hole"]), ("Via[0-1]_600:300_um", 600.0, 300.0))
        self.assertEqual(b["via_shapes"], [("F.Cu", 600.0), ("B.Cu", 600.0)])
        self.assertEqual(len(b["outline"]), 5)
        self.assertEqual(sorted(b["pads"]), ["J1-1", "R1-1", "R1-2", "R2-1", "R2-2"])  # R9 is not placed
        self.assertEqual(b["pads"]["J1-1"]["layers"], {0, 1})
        self.assertEqual(b["pads"]["R1-1"]["layers"], {0})
        self.assertEqual(b["pads"]["R2-1"]["layers"], {1})                              # a back-side part
        r2 = b["pads"]["R2-1"]                                                           # mirrored, then turned 90
        self.assertAlmostEqual(r2["x"], 18000)
        self.assertAlmostEqual(r2["y"], -4500)
        # the board's keepout, and each placed R's own (its via keepout is not an obstacle to tracks)
        self.assertEqual(sorted(k[0] for k in b["keepouts"]), [[0], [0], [1]])
        self.assertEqual(b["widths"]["N (b)"], 500.0)
        self.assertEqual(b["nets"]["A"], ["R1-1", "R2-1", "J1-1"])

    def test_what_is_not_a_board_is_refused(self):
        with self.assertRaisesRegex(ValueError, "not a Specctra DSN"):
            tb.read_dsn("(session x)")
        with self.assertRaisesRegex(ValueError, "unknown unit"):
            tb.read_dsn("(pcb x (unit furlong) (structure (layer F.Cu)))")
        with self.assertRaisesRegex(ValueError, "no copper layer"):
            tb.read_dsn("(pcb x (resolution um 10) (structure))")
        with self.assertRaisesRegex(ValueError, "no boundary and no pad"):
            tb.dsn_to_srj("(pcb x (resolution mm 10) (structure (layer F.Cu)))")

    def test_defaults_and_a_rectangular_boundary(self):
        b = tb.read_dsn("(pcb x (resolution mil 1) (structure (layer L) (boundary (rect pcb 0 0 100 50)) (via V)) "
                        "(library (padstack V (shape (circle L 20)))))")
        self.assertAlmostEqual(b["width"], 250.0)
        self.assertEqual(b["clearance"], 200.0)
        self.assertEqual(b["outline"][2], (2540.0, 1270.0))
        self.assertAlmostEqual(b["via_pad"], 508.0)
        self.assertAlmostEqual(b["via_hole"], 254.0)   # no drill in the name: half the pad


    def test_pads_of_one_number_and_a_via_on_every_layer(self):
        dsn = ('(pcb x (resolution um 10) (unit um) (structure (layer F.Cu) (layer B.Cu) '
               '(boundary (rect pcb 0 0 9000 9000)) (via V)) '
               '(placement (component C (place U1 1000 1000 front 0)) (component D (place U2 5000 5000 front 0))) '
               '(library (image C (pin P 1 0 0) (pin P 1@1 1000 0) (pin P 1@2 2000 0) (pin P 2@x 0 1000) (pin P 3@1 0 2000)) '
               '(image D (pin P 1 0 0) (pin P 3 0 1000)) '
               '(padstack P (shape (circle F.Cu 400))) (padstack V (shape (circle signal 600)))) '
               '(network (net A (pins U1-1 U2-1)) (net B (pins U1-3@1 U2-3))))')
        b = tb.read_dsn(dsn)
        self.assertEqual(b["nets"]["A"], ["U1-1", "U2-1", "U1-1@1", "U1-1@2"])   # the further pads of pin 1
        self.assertEqual(b["nets"]["B"], ["U1-3@1", "U2-3"])                      # one named outright is not doubled
        self.assertEqual(b["via_shapes"], [("F.Cu", 600.0), ("B.Cu", 600.0)])
        srj, board = tb.dsn_to_srj(dsn)
        a = [c for c in srj["connections"] if c["name"] == "A"][0]
        self.assertEqual([p["pointId"] for p in a["pointsToConnect"]], ["U1-1", "U2-1", "U1-1@1", "U1-1@2"])
        self.assertEqual(len([o for o in srj["obstacles"] if o["connectedTo"] == ["A"]]), 4)
        self.assertEqual(len([o for o in srj["obstacles"] if not o["connectedTo"]]), 1)   # 2@x belongs to no net
        via = {"connection_name": "A", "route": [{"route_type": "via", "x": 1, "y": 1}]}
        text, _ = tb.traces_to_ses(board, [via])
        self.assertIn("(shape (circle F.Cu 6000 0 0))", text)
        self.assertIn("(shape (circle B.Cu 6000 0 0))", text)


class ToSrj(unittest.TestCase):
    def test_srj(self):
        srj, board = tb.dsn_to_srj(DSN)
        self.assertEqual(srj["layerCount"], 2)
        self.assertAlmostEqual(srj["minTraceWidth"], 0.2)
        self.assertAlmostEqual(srj["defaultObstacleMargin"], 0.15)
        self.assertAlmostEqual(srj["minViaPadDiameter"], 0.6)
        self.assertAlmostEqual(srj["minViaHoleDiameter"], 0.3)
        self.assertEqual(srj["bounds"], {"minX": 0.0, "maxX": 20.0, "minY": -10.0, "maxY": 0.0})
        self.assertEqual(len(srj["outline"]), 5)
        names = {c["name"]: c for c in srj["connections"]}
        self.assertEqual(sorted(names), ["A", "N (b)"])            # one pad, or none on the board: no connection
        self.assertAlmostEqual(names["N (b)"]["nominalTraceWidth"], 0.5)
        self.assertAlmostEqual(names["A"]["nominalTraceWidth"], 0.2)
        by_id = {p["pointId"]: p for p in names["A"]["pointsToConnect"]}
        self.assertEqual(by_id["J1-1"]["layers"], ["top", "bottom"])  # a through-hole pad
        self.assertNotIn("layer", by_id["J1-1"])
        self.assertEqual(by_id["R1-1"]["layer"], "top")
        self.assertEqual(by_id["R2-1"]["layer"], "bottom")
        for o in srj["obstacles"]:
            self.assertEqual(o["type"], "rect")
            self.assertGreater(o["width"], 0)
            self.assertGreater(o["height"], 0)
        pads = [o for o in srj["obstacles"] if o["connectedTo"]]
        self.assertEqual(sorted(o["connectedTo"][0] for o in pads), ["A", "A", "A", "A", "N (b)", "N (b)"])
        self.assertEqual(len([o for o in srj["obstacles"] if not o["connectedTo"]]), 3)
        oval = [o for o in pads if o["connectedTo"] == ["N (b)"] and o["layers"] == ["top"]][0]
        self.assertAlmostEqual(oval["width"], 0.4)                 # 0.6 by 0.4, turned a quarter by its pin
        self.assertAlmostEqual(oval["height"], 0.6)
        json.dumps(srj)                                            # plain data


class ToSession(unittest.TestCase):
    def setUp(self):
        self.board = tb.dsn_to_srj(DSN)[1]

    def test_wires_vias_and_what_is_dropped(self):
        traces = [
            {"connection_name": "A", "route": [
                {"route_type": "wire", "x": 1.5, "y": -5.0, "width": 0.2, "layer": "top"},
                {"route_type": "wire", "x": 1.5, "y": -5.0, "width": 0.2, "layer": "top"},   # a repeated point
                {"route_type": "wire", "x": 5.0, "y": -5.0, "width": 0.2, "layer": "top"},
                {"route_type": "via", "x": 5.0, "y": -5.0, "from_layer": "top", "to_layer": "bottom"},
                {"route_type": "wire", "x": 5.0, "y": -5.0, "width": 0.2, "layer": "bottom"},
                {"route_type": "wire", "x": 9.0, "y": -5.0, "width": 0.2, "layer": "bottom"},
                {"route_type": "wire", "x": 9.5, "y": -5.0, "width": 0.4, "layer": "bottom"},   # a new width
                {"route_type": "jumper", "start": {}, "end": {}},
                {"route_type": "wire", "x": 1.0, "y": 1.0, "width": 0.2, "layer": "inner7"},    # no such layer
            ]},
            {"connection_name": "N (b)_mst1", "route": [
                {"route_type": "wire", "x": 2.5, "y": -5.0, "layer": "top"},                    # no width: the board's
                {"route_type": "wire", "x": 3.0, "y": -6.0, "layer": "top"}]},
            {"connection_name": "nobody", "route": [{"route_type": "wire", "x": 0, "y": 0, "width": 1, "layer": "top"}]},
            {"connection_name": "A", "route": [{"route_type": "wire", "x": 0, "y": 0, "width": 1, "layer": "top"}]},
        ]
        text, counts = tb.traces_to_ses(self.board, traces, "b")
        self.assertEqual(counts, {"wires": 4, "vias": 1, "dropped": 2})
        self.assertIn("(wire (path F.Cu 2000  15000 -50000  50000 -50000))", text)
        self.assertIn('(via Via[0-1]_600:300_um 50000 -50000)', text)
        self.assertIn("(wire (path B.Cu 2000  50000 -50000  90000 -50000))", text)
        self.assertIn("(wire (path B.Cu 4000  90000 -50000  95000 -50000))", text)
        self.assertIn('(net "N (b)"', text)
        self.assertIn("(wire (path F.Cu 2000  25000 -50000  30000 -60000))", text)
        self.assertIn('(padstack Via[0-1]_600:300_um', text)
        self.assertIn("(shape (circle B.Cu 6000 0 0))", text)
        self.assertNotIn("nobody", text)
        session = tree(text)[0]                                     # it parses, as the tools read sessions
        self.assertEqual(session[0], "session")
        self.assertEqual(session[1], "b.ses")

    def test_the_session_is_in_tenths_of_a_micrometre_whatever_the_dsn_used(self):
        board = tb.dsn_to_srj("(pcb x (resolution mm 1000) (structure (layer L) (boundary (rect pcb 0 0 9 9))) "
                              "(placement (component C (place U1 1 1 front 0) (place U2 5 5 front 0))) "
                              "(library (image C (pin P 1 0 0)) (padstack P (shape (circle L 0.4)))) "
                              "(network (net A (pins U1-1 U2-1))))")[1]
        wire = {"connection_name": "A", "route": [{"route_type": "wire", "x": 1, "y": 1, "width": 0.25, "layer": "top"},
                                                  {"route_type": "wire", "x": 5, "y": 5, "width": 0.25, "layer": "top"}]}
        text, _ = tb.traces_to_ses(board, [wire])
        self.assertIn("(resolution um 10)", text)
        self.assertIn("(wire (path L 2500  10000 10000  50000 50000))", text)

    def test_nothing_routed_is_still_a_session(self):
        for traces in (None, []):
            text, counts = tb.traces_to_ses(self.board, traces)
            self.assertEqual(counts, {"wires": 0, "vias": 0, "dropped": 0})
            self.assertNotIn("(net ", text)
            self.assertNotIn("(padstack", text)
            self.assertEqual(tree(text)[0][0], "session")

    def test_net_of_trace_and_quote(self):
        nets = {"A": [], "AB": [], "N (b)": []}
        self.assertEqual(tb.net_of_trace("AB", nets), "AB")
        self.assertEqual(tb.net_of_trace("AB_mst0", nets), "AB")   # the longest net it starts with
        self.assertEqual(tb.net_of_trace("A-1", nets), "A")
        self.assertIsNone(tb.net_of_trace("A2", nets))             # another net's name, not a suffix
        self.assertIsNone(tb.net_of_trace("ABC", nets))
        self.assertIsNone(tb.net_of_trace("zzz", dict(nets, **{"": []})))   # an unnamed net claims nothing
        self.assertIsNone(tb.net_of_trace("zzz", nets))
        self.assertEqual(tb.quote("GND"), "GND")
        self.assertEqual(tb.quote("a b"), '"a b"')
        self.assertEqual(tb.quote(""), '""')


class Routing(unittest.TestCase):
    def run_route(self, result, returncode=0):
        seen = {}

        class Done:
            pass

        def runner(cmd, cwd=None):
            seen["cmd"], seen["cwd"] = cmd, cwd
            with open(cmd[3], encoding="utf-8") as f:
                seen["srj"] = json.load(f)
            if result is not None:
                with open(cmd[4], "w", encoding="utf-8") as f:
                    json.dump(result, f)
            done = Done()
            done.returncode = returncode
            return done

        with tempfile.TemporaryDirectory() as d:
            dsn, ses = os.path.join(d, "b.dsn"), os.path.join(d, "b.ses")
            with open(dsn, "w", encoding="utf-8") as f:
                f.write(DSN)
            code = tb.route(dsn, ses, d, 33.9, node="nodeX", runner=runner)
            with open(ses, encoding="utf-8") as f:
                return code, f.read(), seen

    def test_solved(self):
        trace = {"connection_name": "A", "route": [{"route_type": "wire", "x": 0, "y": 0, "width": 0.2, "layer": "top"},
                                                   {"route_type": "wire", "x": 1, "y": 0, "width": 0.2, "layer": "top"}]}
        code, text, seen = self.run_route({"solved": True, "failed": False, "traces": [trace]})
        self.assertEqual(code, 0)
        self.assertIn("(wire (path F.Cu 2000  0 0  10000 0))", text)
        self.assertEqual(seen["cmd"][0], "nodeX")
        self.assertTrue(seen["cmd"][1].endswith("tscircuit_run.mjs"))
        self.assertEqual(seen["cmd"][5], "33.9")   # not truncated: under a second is not zero
        self.assertEqual(seen["cwd"], seen["cmd"][2])
        self.assertEqual(len(seen["srj"]["connections"]), 2)

    def test_failed_or_no_answer_writes_an_empty_session_and_exits_2(self):
        for result, rc in (({"solved": False, "failed": True, "error": "No path", "traces": []}, 2), (None, 1),
                           ({"solved": True, "traces": []}, 1)):
            code, text, _ = self.run_route(result, rc)
            self.assertEqual(code, 2)
            self.assertNotIn("(wire", text)

    def test_command_line(self):
        with self.assertRaises(SystemExit):
            tb.main(["route", "a.dsn"])
        with tempfile.TemporaryDirectory() as d:
            dsn = os.path.join(d, "b.dsn")
            with open(dsn, "w", encoding="utf-8") as f:
                f.write(DSN)
            # a node that is not there: the bridge still writes a session and reports failure
            with self.assertRaises(OSError):
                tb.main(["route", dsn, os.path.join(d, "b.ses"), "--autorouter", d, "--node", os.path.join(d, "no-node")])


if __name__ == "__main__":
    unittest.main()
