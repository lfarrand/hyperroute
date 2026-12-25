# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan items 363 and 364: one native job routes a pair, a plane net and other nets around kept copper. KiCad then checks DRC."""
import collections
import json
import subprocess
import tempfile
import unittest
from pathlib import Path

import test_pair_pour_refill as refill

KEPT = """(segment (start 5 13) (end 15 13) (width 0.25) (layer "F.Cu") (net "K") (uuid "00000000-0000-4000-8000-000000000001"))
(via (at 15 13) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "K") (uuid "00000000-0000-4000-8000-000000000002"))
(arc (start 15 13) (mid 16 14) (end 17 13) (width 0.25) (layer "B.Cu") (net "K") (uuid "00000000-0000-4000-8000-000000000003"))
(segment (start 17 13) (end 20 13) (width 0.25) (layer "B.Cu") (net "K") (uuid "00000000-0000-4000-8000-000000000004"))
"""
# Reference: pads (name, x, y, net). D1 protects the pair, and J1 has a second row with the opposite order.
PARTS = {
    "U1": [("1", 5, 5, "D_P"), ("2", 5, 5.6, "D_N")],
    "D1": [("1", 15, 8, "D_P"), ("2", 15, 8.6, "D_N")],
    "J1": [("A6", 25, 5, "D_P"), ("A7", 25, 5.6, "D_N"), ("B7", 28, 5, "D_N"), ("B6", 28, 5.6, "D_P")],
    "R1": [("1", 5, 10.5, "S"), ("2", 25, 10.5, "S")],
    "R2": [("1", 5, 13, "K"), ("2", 25, 13, "K")],
    "R3": [("1", 5, 18.5, "X"), ("2", 25, 18.5, "X")],
    "C1": [("1", 8, 16, "GND"), ("2", 15, 17, "GND"), ("3", 22, 16, "GND")],
}


def board_text():
    parts = ""
    for ref, pads in PARTS.items():
        rows = "".join(f'(pad "{pin}" smd rect (at {x} {y}) (size 0.3 0.3) (layers "F.Cu" "F.Mask") (net "{net}"))\n'
                       for pin, x, y, net in pads)
        parts += (f'(footprint "T:{ref}" (layer "F.Cu") (at 0 0) (property "Reference" "{ref}" (at 0 0 0) (layer "F.Fab")) '
                  f'(attr smd)\n{rows})\n')
    return ('(kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0") (general (thickness 1.6))\n'
            '(layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) '
            '(3 "B.Mask" user) (25 "Edge.Cuts" user) (35 "F.Fab" user))\n(setup (pad_to_mask_clearance 0))\n' + parts + KEPT +
            '(zone (net "GND") (layer "In1.Cu") (hatch edge 0.5) (connect_pads (clearance 0.2)) (min_thickness 0.2) '
            '(fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))\n'
            ' (polygon (pts (xy 0.5 0.5) (xy 29.5 0.5) (xy 29.5 19.5) (xy 0.5 19.5))))\n'
            '(gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")))\n')


@unittest.skipUnless((refill.pcbnew and refill.KICAD_CLI and refill.ROUTER) or refill.os.environ.get("KR_REQUIRE_LIVE") == "1",
                     "needs KiCad 10 and KR_ROUTER")
class NativeJob(unittest.TestCase):
    def test_one_job_connects_all_nets_that_are_not_skipped(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            source = tmp / "job.kicad_pcb"
            source.write_text(board_text(), encoding="utf-8")
            refill.rt.export_for_routing(str(source), str(tmp / "job.dsn"))
            rule = {"name": "D", "width_um": 200, "gap_um": 200,
                    "path": [["U1-1", "U1-2"], ["D1-1", "D1-2"], ["J1-A6", "J1-A7"]]}
            plan = {"schema_version": 1, "stages": [{"stage": "diff_pairs", "params": {"pair_rules": [rule]}},
                                                    {"stage": "route"}, {"stage": "verify"}]}
            (tmp / "plan.json").write_text(json.dumps(plan), encoding="utf-8")
            done = subprocess.run([refill.ROUTER, "--input", str(tmp / "job.dsn"), "--output", str(tmp / "job.ses"),
                                   "--pcb-in", str(source), "--pcb-out", str(tmp / "native.kicad_pcb"),
                                   "--plan", str(tmp / "plan.json"), "--plan-report", str(tmp / "stages.json"),
                                   "--report", str(tmp / "report.json"), "--skip-net", "GND", "--skip-net", "X"],
                                  capture_output=True, text=True)
            self.assertEqual(done.returncode, 0, done.stderr)
            report = json.loads((tmp / "report.json").read_text(encoding="utf-8"))
            self.assertEqual((report["connections"], report["connections_routed"], report["nets_skipped"]), (10, 10, 2))
            text = (tmp / "native.kicad_pcb").read_text(encoding="utf-8")
            self.assertIn(KEPT, text)

            native = refill.pcbnew.LoadBoard(str(tmp / "native.kicad_pcb"))
            tracks = collections.defaultdict(set)
            for track in native.GetTracks():
                tracks[track.GetNetname()].add("via" if track.Type() == refill.pcbnew.PCB_VIA_T else track.GetLayerName())
            # Each GND pad has a via to the pour, and no GND track is on the layer of the pour.
            self.assertIn("via", tracks["GND"])
            self.assertLessEqual(tracks["GND"], {"F.Cu", "via"})
            self.assertNotIn("X", tracks)
            refill.pcbnew.ZONE_FILLER(native).Fill(native.Zones())
            session = refill.pcbnew.LoadBoard(str(source))
            refill.rt.apply_session(refill.pcbnew, session, str(tmp / "job.ses"))
            for name, board in (("native", native), ("session", session)):
                with self.subTest(output=name):
                    routed = tmp / f"{name}-filled.kicad_pcb"
                    board.Save(str(routed))
                    # Only the skipped net X is open.
                    self.assertEqual(refill.PairPourRefill.drc(self, routed), (collections.Counter(), 1))

    def test_copper_without_a_net_is_refused(self):
        # KiCad does not write a track or a via without a net to the DSN, so a new track could touch it.
        # The copper must not touch a pad: KiCad then gives it the net of the pad.
        for kind in ("track", "via"):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory() as tmp:
                tmp = Path(tmp)
                source = tmp / "job.kicad_pcb"
                source.write_text(board_text(), encoding="utf-8")
                pcbnew = refill.pcbnew
                board = pcbnew.LoadBoard(str(source))
                item = pcbnew.PCB_TRACK(board) if kind == "track" else pcbnew.PCB_VIA(board)
                item.SetPosition(pcbnew.VECTOR2I_MM(12, 2))
                if kind == "track":
                    item.SetEnd(pcbnew.VECTOR2I_MM(18, 2))
                    item.SetWidth(pcbnew.FromMM(0.25))
                else:
                    item.SetDrill(pcbnew.FromMM(0.3))
                    item.SetWidth(pcbnew.FromMM(0.6))
                board.Add(item)
                board.Save(str(source))
                refill.rt.export_for_routing(str(source), str(tmp / "job.dsn"))
                (tmp / "plan.json").write_text('{"schema_version": 1, "stages": [{"stage": "diff_pairs"}]}', encoding="utf-8")
                done = subprocess.run([refill.ROUTER, "--input", str(tmp / "job.dsn"), "--output", str(tmp / "job.ses"),
                                       "--pcb-in", str(source), "--pcb-out", str(tmp / "native.kicad_pcb"),
                                       "--plan", str(tmp / "plan.json")], capture_output=True, text=True)
                self.assertNotEqual(done.returncode, 0)
                self.assertIn(f"Only the PCB has a {kind} without a net", done.stderr)
                self.assertFalse((tmp / "native.kicad_pcb").exists())

    def test_pair_trunk_width_and_breakout_limits_drc_clean(self):
        # Plan item 368: fine-pitch breakout (120 um) escaping flanking pads into 280 um / 150 um trunk on F.Cu.
        pcb_text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0") (general (thickness 1.6))\n'
            '(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) '
            '(25 "Edge.Cuts" user) (35 "F.Fab" user))\n(setup (pad_to_mask_clearance 0))\n'
            '(footprint "T:U1" (layer "F.Cu") (at 0 0) (property "Reference" "U1" (at 5 6 0) (layer "F.Fab")) (attr smd)\n'
            ' (pad "1" smd rect (at 5 8) (size 0.5 0.25) (layers "F.Cu" "F.Mask") (net "A_P"))\n'
            ' (pad "2" smd rect (at 5 8.38) (size 0.5 0.25) (layers "F.Cu" "F.Mask") (net "A_N")))\n'
            '(footprint "T:J1" (layer "F.Cu") (at 0 0) (property "Reference" "J1" (at 25 6 0) (layer "F.Fab")) (attr smd)\n'
            ' (pad "1" smd rect (at 25 8) (size 0.5 0.25) (layers "F.Cu" "F.Mask") (net "A_P"))\n'
            ' (pad "2" smd rect (at 25 8.5) (size 0.5 0.25) (layers "F.Cu" "F.Mask") (net "A_N")))\n'
            '(footprint "T:K1" (layer "F.Cu") (at 0 0) (property "Reference" "K1" (at 5 5 0) (layer "F.Fab")) (attr smd)\n'
            ' (pad "1" smd rect (at 5.25 7.65) (size 1.5 0.2) (layers "F.Cu" "F.Mask") (net "OBS1")))\n'
            '(footprint "T:K2" (layer "F.Cu") (at 0 0) (property "Reference" "K2" (at 5 11 0) (layer "F.Fab")) (attr smd)\n'
            ' (pad "1" smd rect (at 5.25 8.73) (size 1.5 0.2) (layers "F.Cu" "F.Mask") (net "OBS2")))\n'
            '(gr_rect (start 0 0) (end 30 16) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")))\n'
        )
        pro = {
            "board": {"design_settings": {"rules": {
                "min_track_width": 0.10, "min_clearance": 0.12, "min_copper_edge_clearance": 0.50,
                "min_via_diameter": 0.50, "min_through_hole_diameter": 0.30, "min_via_annular_width": 0.10,
                "min_hole_clearance": 0.25, "min_hole_to_hole": 0.25,
            }}},
            "net_settings": {"classes": [{
                "name": "Default", "clearance": 0.12, "track_width": 0.12, "via_diameter": 0.50, "via_drill": 0.30,
            }]},
        }
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            source = tmp / "trunk.kicad_pcb"
            source.write_text(pcb_text, encoding="utf-8")
            (tmp / "trunk.kicad_pro").write_text(json.dumps(pro), encoding="utf-8")
            refill.rt.export_for_routing(str(source), str(tmp / "trunk.dsn"))
            rule = {
                "name": "A", "trunk_width_um": 280, "trunk_gap_um": 150, "breakout_width_um": 120,
                "max_breakout_mm": 2.5, "narrow_leg_layers": ["F.Cu"], "max_narrow_share": 0.25,
            }
            plan = {"schema_version": 1, "stages": [
                {"stage": "diff_pairs", "params": {"pair_rules": [rule]}},
                {"stage": "verify"},
            ]}
            (tmp / "plan.json").write_text(json.dumps(plan), encoding="utf-8")
            done = subprocess.run([
                refill.ROUTER, "--input", str(tmp / "trunk.dsn"), "--output", str(tmp / "trunk.ses"),
                "--pcb-in", str(source), "--pcb-out", str(tmp / "native.kicad_pcb"),
                "--plan", str(tmp / "plan.json"), "--plan-report", str(tmp / "stages.json"),
            ], capture_output=True, text=True)
            self.assertEqual(done.returncode, 0, done.stderr)
            pair0 = json.loads((tmp / "stages.json").read_text(encoding="utf-8"))["stages"][0]["pairs"][0]
            self.assertTrue(pair0["ok"])
            widths = {round(row["width_um"]) for row in pair0["length_by_width_layer"]}
            self.assertIn(120, widths)
            self.assertIn(280, widths)

            # Verify zero KiCad 10.0.9 DRC violations and zero unconnected items on both native PCB and session import.
            (tmp / "native.kicad_pro").write_text(json.dumps(pro), encoding="utf-8")
            self.assertEqual(refill.PairPourRefill.drc(self, tmp / "native.kicad_pcb"), (collections.Counter(), 0))
            session = refill.pcbnew.LoadBoard(str(source))
            refill.rt.apply_session(refill.pcbnew, session, str(tmp / "trunk.ses"))
            sess_pcb = tmp / "session.kicad_pcb"
            (tmp / "session.kicad_pro").write_text(json.dumps(pro), encoding="utf-8")
            session.Save(str(sess_pcb))
            self.assertEqual(refill.PairPourRefill.drc(self, sess_pcb), (collections.Counter(), 0))


if __name__ == "__main__":
    unittest.main()
