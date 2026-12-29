# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Headless checks for the open connection list and its transient marks."""
import copy
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "kicad_plugin"))

import board_fact_verify
import open_connection_locator as locator


# A keepout cuts off U1-1 on both layers. The second pair spans a local conflict.
BOARD = """(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.05) (type default))
    (fill no) (layer "Edge.Cuts"))
  (footprint "Test:U" (layer "F.Cu") (at 4 5) (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "A"))
    (pad "2" smd rect (at 12 10) (size 1 1) (layers "F.Cu") (net "B")))
  (footprint "Test:J" (layer "B.Cu") (at 32 5) (property "Reference" "J1")
    (pad "3" thru_hole circle (at 0 0) (size 1 1) (drill 0.4) (layers "*.Cu") (net "A"))
    (pad "4" smd rect (at 0 10) (size 1 1) (layers "B.Cu") (net "B")))
  (zone (net "") (layers "F.Cu" "B.Cu") (hatch edge 0.5)
    (keepout (tracks not_allowed) (vias not_allowed) (pads allowed)
      (copperpour not_allowed) (footprints allowed))
    (polygon (pts (xy 8 0) (xy 10 0) (xy 10 30) (xy 8 30))))
  (segment (start 20 12) (end 21 18) (width 0.2) (layer "F.Cu") (net "CLK")))
"""

BARE = dict(schema_version="unrouted_explain.v1", status="bare_board_no_path",
            bare_board_proven=True, has_core=False, reason=None,
            window=dict(x0_um=0, y0_um=-30000, x1_um=40000, y1_um=0),
            bare_board_obstacles=[
                {"id": "wall", "class": "keepout", "layer": -1, "layer_name": "",
                 "x_um": 9000, "y_um": -15000, "detail": "wire_keepout"}])

WINDOW = dict(schema_version="unrouted_explain.v1", status="window_unsat_core",
              bare_board_proven=False, has_core=True, reason=None,
              window=dict(x0_um=18000, y0_um=-19000, x1_um=24000, y1_um=-11000),
              total_candidates_tried=7, core_nets=["B", "CLK"],
              contended=[dict(kind="track", nets=["B", "CLK"], layer=0, layer_name="F.Cu",
                              x_um=20000, y_um=-12000, x2_um=21000, y2_um=-18000)])


def report():
    return {"unrouted_details": [
        dict(net="B", missing=1, explain=[
            dict(pad="U1-2", kind="blocked by other nets", stage="negotiation",
                 x_mm=20, y_mm=-12, blockers=[dict(net="CLK", cells=5, reverse_cells=2)],
                 scoped_core=copy.deepcopy(WINDOW))]),
        dict(net="A", missing=1, explain=[
            dict(pad="U1-1", kind="static", stage="no path", x_mm=4, y_mm=-5,
                 blockers=[], scoped_core=copy.deepcopy(BARE))])
    ]}


class TestLocator(unittest.TestCase):
    def test_walled_pad_and_window(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "two_opens.kicad_pcb"
            path.write_text(BOARD, encoding="utf-8")
            before = hashlib.sha256(path.read_bytes()).digest()
            snapshot = board_fact_verify.extract_native_board_facts(str(path))
            original = copy.deepcopy(snapshot)
            rows = locator.parse_report(json.dumps(report()), snapshot)
            a, b = rows
            self.assertEqual((a.net, a.cause_code, a.proof_scope), ("A", "static", "bare_board"))
            self.assertEqual(a.source, locator.Pad("U1-1", "U1", "1", (4, 5), ("F.Cu",)))
            self.assertEqual(a.target, locator.Pad("J1-3", "J1", "3", (32, 5), ("B.Cu", "F.Cu")))
            self.assertEqual((b.net, b.cause_code, b.proof_scope), ("B", "blocked by other nets", "window"))
            self.assertEqual(b.source, locator.Pad("U1-2", "U1", "2", (16, 15), ("F.Cu",)))
            self.assertEqual(b.target, locator.Pad("J1-4", "J1", "4", (32, 15), ("B.Cu",)))
            self.assertEqual(b.blocking_nets, (("CLK", 5, 2),))
            self.assertEqual(b.objects, (locator.Blocker("track", ("B", "CLK"), 0, "F.Cu",
                                                        ((20, 12), (21, 18))),))
            self.assertEqual(b.window, (18, 11, 24, 19))
            self.assertIn("bare board", a.proof_label)
            self.assertIn("no solution among 7 candidates in this window", b.proof_label)
            self.assertIn("(18.0, 11.0, 24.0, 19.0) mm", b.proof_label)
            self.assertNotIn("board", locator.render_text([b]))
            self.assertNotIn("no path", locator.render_json([b]))

            view = locator.Locator(rows)
            self.assertEqual(view.select(0), locator.Selection((4, 5, 32, 15), (
                locator.Mark("pad", ((4, 5),), ("F.Cu",), "U1-1"),
                locator.Mark("pad", ((32, 5),), ("B.Cu", "F.Cu"), "J1-3"),
                locator.Mark("keepout", ((9, 15),), (), "wall"))))
            self.assertEqual(view.select(1), locator.Selection((16, 11, 32, 19), (
                locator.Mark("pad", ((16, 15),), ("F.Cu",), "U1-2"),
                locator.Mark("pad", ((32, 15),), ("B.Cu",), "J1-4"),
                locator.Mark("track", ((20, 12), (21, 18)), ("F.Cu",), "B/CLK"))))
            view.select(None)
            self.assertIsNone(view.selection)
            self.assertEqual(snapshot, original)
            self.assertEqual(hashlib.sha256(path.read_bytes()).digest(), before)

    def test_demo_each_open_has_a_diagnostic_mark(self):
        path = ROOT / "bench/sweeps/2026-11-22_completeness-gaps/runs/default_video.route.json"
        data = json.loads(path.read_bytes())
        rows = locator.parse_report(data)
        details = data["unrouted_details"]
        self.assertEqual(len(rows), sum(d["missing"] for d in details))
        self.assertEqual(len(rows), 111)
        view = locator.Locator(rows)
        expected = {(d["net"], e["pad"]): e for d in details for e in d["explain"]}
        for i, row in enumerate(rows):
            entry = expected[row.net, row.source.name]
            self.assertEqual(row.cause_code, entry["kind"])
            self.assertEqual(row.proof_scope, "unknown")  # before scoped_core
            self.assertIsNone(row.source.position)
            self.assertIsNone(row.target)
            x, y = entry["x_mm"], -entry["y_mm"]
            self.assertEqual(view.select(i), locator.Selection((x, y, x, y), (
                locator.Mark("diagnostic", ((x, y),), (), row.net),)))
        details.reverse()
        again = locator.parse_report(json.dumps(data))
        self.assertEqual(locator.render_text(rows), locator.render_text(again))
        self.assertEqual(locator.render_json(rows), locator.render_json(again))
        self.assertEqual(json.loads(locator.render_json(rows))[0]["net"], rows[0].net)

    def test_no_proof_from_missing_or_contradictory_fields(self):
        for core in (None, [], {}, dict(BARE, schema_version="v2"), dict(BARE, has_core=True),
                     dict(BARE, proof_scope="window"), dict(BARE, bare_board_proven=1),
                     dict(BARE, status=None), dict(WINDOW, scope="bare_board"),
                     dict(WINDOW, window=None), dict(WINDOW, window={"x0_um": 1}),
                     dict(WINDOW, window=dict(WINDOW["window"], y1_um=-30000)),
                     dict(WINDOW, window=dict(WINDOW["window"], x0_um=float("nan"))),
                     {k: v for k, v in BARE.items() if k != "bare_board_proven"}):
            with self.subTest(core=core):
                data = report()
                entry = data["unrouted_details"][0]["explain"][0]
                entry["scoped_core"] = core
                row = locator.parse_report(data)[1]
                self.assertEqual(row.proof_scope, "unknown")
                self.assertIsNone(row.window)
                self.assertNotIn("bare board", locator.render_text([row]))
                self.assertEqual(row.proof_label, "Proof scope unknown")
        data = report()
        data["unrouted_details"][1]["explain"][0]["proof_scope"] = None
        self.assertEqual(locator.parse_report(data)[0].proof_scope, "unknown")

    def test_ratsnest_target_and_duplicate_pad_numbers(self):
        pads = [dict(ref="U1", pad_number=2, dsn_pin="U1-2", net="B", x_mm=0, y_mm=0),
                dict(ref="J1", pad_number=4, dsn_pin="J1-4@1", net="B", x_mm=9, y_mm=9),
                dict(ref="J1", pad_number=4, dsn_pin="J1-4@2", net="B", x_mm=1, y_mm=1)]
        self.assertIsNone(locator.parse_report(report(), {"pads": pads})[1].target)
        targets = {("B", "U1-2"): "J1-4@2"}
        row = locator.parse_report(report(), {"pads": pads}, targets)[1]
        self.assertEqual(row.target, locator.Pad("J1-4@2", "J1", "4", (1, 1), ()))
        self.assertEqual(row.source.position, (0, 0))
        for pad in pads:
            del pad["dsn_pin"]
        self.assertIsNone(locator.parse_report(report(), {"pads": pads})[1].target)

    def test_early_stop_still_identifies_the_only_pair(self):
        snapshot = board_fact_verify.extract_native_board_facts(pcb_text=BOARD)
        data = {"unrouted_details": [dict(net="A", missing=1, reasons=["limit"])]}
        row, = locator.parse_report(data, snapshot)
        self.assertEqual((row.source.name, row.target.name), ("J1-3", "U1-1"))
        self.assertEqual(row.proof_scope, "unknown")
        self.assertEqual(locator.Locator([row]).select(0).viewport, (4, 5, 32, 5))

    def test_window_label_uses_only_numeric_counts(self):
        data = report()
        entry = data["unrouted_details"][0]["explain"][0]
        entry["scoped_core"]["total_candidates_tried"] = "bare board"
        entry["scoped_core"]["statement"] = "no path on the bare board"
        row = locator.parse_report(data)[1]
        self.assertIn("in this window", row.proof_label)
        self.assertNotIn("bare board", locator.render_json([row]))

    def test_rules_have_no_fake_location_and_points_keep_their_layers(self):
        data = report()
        window, bare = (d["explain"][0]["scoped_core"] for d in data["unrouted_details"])
        bare["bare_board_obstacles"].append({"class": "via_rule", "id": "r", "layer": -1})
        window["contended"] += [
            dict(kind="via", layer=-1, nets=["N", "B"], x_um=0, y_um=500),
            dict(kind="cell", layer=1, layer_name="B.Cu", nets=["N", "B"], x_um=25500, y_um=0)]
        rows = locator.parse_report(data)
        self.assertIn("via_rule r", locator.render_text(rows))
        view = locator.Locator(rows)
        self.assertEqual([m.kind for m in view.select(0).marks], ["keepout", "diagnostic"])
        self.assertEqual(view.select(1).marks[1:], (
            locator.Mark("via", ((0, -0.5),), (), "B/N"),
            locator.Mark("cell", ((25.5, 0),), ("B.Cu",), "B/N")))
        self.assertEqual(view.selection.viewport, (0, -0.5, 25.5, 19))

    def test_incomplete_report_and_zero_opens(self):
        rows = locator.parse_report({"unrouted_details": [dict(net="X", missing=2,
                                    reasons=["limit"], explain=[dict(pad="*", kind="timeout")])]})
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows[0].stage, "limit")
        self.assertEqual(locator.Locator(rows).select(0), locator.Selection(None, ()))
        empty = locator.parse_report({"unrouted_details": []})
        self.assertEqual(locator.render_text(empty), "")
        self.assertEqual(locator.render_json(empty), "[]")
        for index in (-1, 0):
            with self.assertRaises(IndexError):
                locator.Locator(empty).select(index)


class TestEditorLocator(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / "two_opens.kicad_pcb"
        board = BOARD
        for token, uid in [('pad "1" smd rect', "a1"), ('pad "2" smd rect', "b2"),
                           ('pad "3" thru_hole circle', "a3"), ('pad "4" smd rect', "b4"),
                           ("zone", "wall-id"), ("segment", "track-id")]:
            board = board.replace("(" + token + " ", f'({token} (uuid "{uid}") ')
        self.path.write_text(board, encoding="utf-8")
        self.live = mock.Mock(spec=["focus_connection"])

    def test_checkout_import_and_non_copper_pad(self):
        sys.path.insert(0, str(ROOT))
        self.addCleanup(sys.path.remove, str(ROOT))
        from kicad_plugin import open_connection_locator as checkout

        board = self.path.read_text().replace('(pad "1"', '''
            (pad "5" smd rect (at 8 2) (size 1 1) (layers "F.Mask") (net "A"))
            (pad "1"''')
        self.path.write_text(board)
        view = checkout.EditorLocator(report(), self.path)
        self.assertEqual(view.table_rows()[0][2], "J1-3")

    def test_table_clicks_move_view_and_mark_only_existing_items(self):
        original = self.path.read_bytes()
        view = locator.EditorLocator(report(), self.path)
        a, b = view.table_rows()
        self.assertEqual(a[:6], ("A", "U1-1", "J1-3", "static", "bare_board", "keepout wall"))
        self.assertEqual(b[:6], ("B", "U1-2", "J1-4", "blocked by other nets", "window",
                                 "track B/CLK F.Cu, CLK (5; 2 of its own)"))
        self.assertIn("7 candidates in this window", b[-1])
        self.assertNotIn("board", " ".join(b))
        first = view.focus(0, self.live)
        self.assertEqual(first.marks[-1], locator.Mark("keepout", ((9, 15),), (), "wall"))
        second = view.focus(1, self.live)
        self.assertEqual(second.marks[-1], locator.Mark("track", ((20, 12), (21, 18)), ("F.Cu",), "B/CLK"))
        self.assertEqual(self.live.mock_calls, [
            mock.call.focus_connection(("a1", "a3", "wall-id"), dict(
                center_mm=dict(x_mm=18, y_mm=10),
                zoom_bbox_mm=dict(x_min_mm=3, y_min_mm=4, x_max_mm=33, y_max_mm=16))),
            mock.call.focus_connection(("b2", "b4", "track-id"), dict(
                center_mm=dict(x_mm=24, y_mm=15),
                zoom_bbox_mm=dict(x_min_mm=15, y_min_mm=10, x_max_mm=33, y_max_mm=20)))])
        self.assertEqual(self.path.read_bytes(), original)

    def test_candidate_only_overlay_and_real_via_pad_and_rule(self):
        self.path.write_text(self.path.read_text()[:-2] + """
            (via (at 27 14) (size 1) (drill 0.5) (layers "F.Cu" "B.Cu") (net "CLK") (uuid "via-id"))
        )""")
        data = report()
        window, bare = (d["explain"][0]["scoped_core"] for d in data["unrouted_details"])
        window["contended"][0]["layer_name"] = "B.Cu"  # same coordinates, different layer
        window["contended"].append(dict(kind="via", nets=["CLK"], x_um=27000, y_um=-14000))
        bare["bare_board_obstacles"].extend([
            {"class": "other_part_pad", "id": "J1-4", "ref": "J1", "x_um": 32000, "y_um": -15000},
            {"class": "via_rule", "id": "vias_forbidden"}])
        view = locator.EditorLocator(data, self.path)
        self.assertIn("via_rule vias_forbidden", view.table_rows()[0][5])
        view.focus(0, self.live)
        self.assertEqual(self.live.focus_connection.call_args.args[0], ("a1", "a3", "wall-id", "b4"))
        selection = view.focus(1, self.live)
        self.assertEqual([m.kind for m in selection.marks], ["pad", "pad", "track", "via"])
        self.assertEqual(self.live.focus_connection.call_args.args[0], ("b2", "b4", "via-id"))

    def test_tree_pad_excludes_off_board_and_open_pads(self):
        board = self.path.read_text().replace('(pad "1"', '''
            (pad "5" smd rect (at 8 2) (size 1 1) (layers "F.Cu") (net "A"))
            (pad "1"''')
        self.path.write_text(board)
        data = report()
        view = locator.EditorLocator(data, self.path)
        self.assertEqual(view.table_rows()[0][2], "J1-3 (tree)")
        data["off_board_pads"] = [{"net": "A", "pad": "J1-3"}]
        self.assertEqual(locator.EditorLocator(data, self.path).table_rows()[0][2], "U1-5")
        data = {"unrouted_details": [dict(net="A", missing=2, reasons=["limit"])]}
        view = locator.EditorLocator(data, self.path)
        self.assertEqual(len(view.rows), 2)
        self.assertEqual(view.focus(0, self.live), locator.Selection(None, ()))
        self.live.focus_connection.assert_called_once_with((), None)  # clear any previous marks

    def test_repeated_cells_share_a_label_and_keep_both_marks(self):
        data = report()
        entry = data["unrouted_details"][0]["explain"][0]
        entry["cause_code"] = "conflict"
        entry["scoped_core"]["contended"] = [
            dict(kind="cell", nets=["B", "CLK"], layer_name="F.Cu", x_um=x, y_um=-12000)
            for x in (21000, 22000)]
        view = locator.EditorLocator(data, self.path)
        self.assertEqual(view.table_rows()[1][3:6], ("conflict", "window", "cell B/CLK F.Cu (x2), CLK (5; 2 of its own)"))
        selection = view.focus(1, self.live)
        self.assertEqual([m.kind for m in selection.marks], ["pad", "pad", "cell", "cell", "diagnostic"])

    def test_draws_candidates_without_a_display(self):
        from hyperroute_ipc import hr_ui
        wx, canvas = mock.Mock(), mock.Mock()
        canvas.GetClientSize.return_value = (400, 240)
        view = locator.EditorLocator(report(), self.path)
        hr_ui._draw_connection(wx, canvas, None)
        hr_ui._draw_connection(wx, canvas, view.select(1))
        dc = wx.PaintDC.return_value
        self.assertEqual(dc.DrawCircle.call_count, 2)
        self.assertEqual(dc.DrawLine.call_count, 1)
        self.assertEqual(dc.DrawLine.call_args.args, (116, 73, 137, 199))
        self.assertIn(mock.call(255, 80, 85), wx.Colour.call_args_list)


if __name__ == "__main__":
    unittest.main()
