# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Live KiCad checks for differential pairs near filled zones and rule areas (items 356 and 390)."""
import collections
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import kicad_roundtrip as rt  # noqa: E402

try:
    import pcbnew
except ImportError:
    pcbnew = None
KICAD_CLI = shutil.which("kicad-cli")
ROUTER = os.environ.get("KR_ROUTER")


def board_text():
    pads = []
    for ref, x in (("U1", 5), ("J1", 25)):
        rows = "".join(f'(pad "{pin}" smd rect (at 0 {y}) (size 0.5 0.25) (layers "F.Cu" "F.Mask") (net "{net}"))\n'
                       for pin, y, net in ((1, 0, "USB_P"), (2, 0.5, "USB_N"), (3, 2, "GND")))
        pads.append(f'(footprint "T:{ref}" (layer "F.Cu") (at {x} 8) (property "Reference" "{ref}" (at 0 -2 0) '
                    f'(layer "F.Fab")) (attr smd)\n{rows})\n')
    zones = "".join(f'(zone (net "GND") (layer "{layer}") (hatch edge 0.5) (connect_pads (clearance 0.2)) '
                    '(min_thickness 0.2) (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))\n'
                    ' (polygon (pts (xy 0.5 0.5) (xy 29.5 0.5) (xy 29.5 15.5) (xy 0.5 15.5))))\n'
                    for layer in ("F.Cu", "B.Cu"))
    vias = "".join(f'(footprint "T:H{i}" (layer "F.Cu") (at {x} {y}) (property "Reference" "H{i}" (at 0 -2 0) '
                   '(layer "F.Fab")) (attr through_hole) (pad "1" thru_hole circle (at 0 0) (size 1 1) (drill 0.5) '
                   '(layers "*.Cu" "*.Mask") (net "GND")))\n' for i, (x, y) in enumerate(((15, 3), (15, 13))))
    return ('(kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0") (general (thickness 1.6))\n'
            '(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user) '
            '(35 "F.Fab" user))\n(setup (pad_to_mask_clearance 0))\n' + "".join(pads) + vias + zones +
            '(gr_rect (start 0 0) (end 30 16) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")))\n')


def write_pair_project(source):
    project = {"board": {"design_settings": {"rules": {"min_clearance": 0.15, "min_track_width": 0.15}}},
               "net_settings": {"classes": [{"name": "Default", "clearance": 0.15, "track_width": 0.15,
                                             "via_diameter": 0.6, "via_drill": 0.3,
                                             "diff_pair_width": 0.15, "diff_pair_gap": 0.15}],
                                "meta": {"version": 4}}}
    source.with_suffix(".kicad_pro").write_text(json.dumps(project), encoding="utf-8")


@unittest.skipUnless((pcbnew and KICAD_CLI and ROUTER) or os.environ.get("KR_REQUIRE_LIVE") == "1",
                     "needs KiCad 10 and KR_ROUTER")
class PairPourRefill(unittest.TestCase):
    def drc_report(self, board, severity):
        report = board.with_suffix(".drc.json")
        subprocess.run([KICAD_CLI, "pcb", "drc", "--format", "json", severity, "-o", str(report), str(board)],
                       check=True, capture_output=True)
        return json.loads(report.read_text(encoding="utf-8"))

    def drc(self, board):
        data = PairPourRefill.drc_report(self, board, "--severity-error")
        return collections.Counter(v["type"] for v in data["violations"]), len(data["unconnected_items"])

    def test_rule_area_tangency_and_overlap(self):
        # Parallel tracks and through vias share the same set of signed edge gaps.
        # KiCad sees only the overlap. The router's additional margin is tested in C++.
        for tracks, vias in ((True, True), (True, False), (False, True)):
            with self.subTest(tracks=tracks, vias=vias), tempfile.TemporaryDirectory() as tmp:
                source = Path(tmp) / "boundary.kicad_pcb"
                rows = ['(kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0") '
                        '(general (thickness 1.6)) (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))',
                        '(gr_rect (start 0 0) (end 30 12) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))']
                expected = []
                for i, um in enumerate((-50, -10, -6, -5, -4, -1, 0, 1, 5, 9, 10, 11, 149)):
                    x = 2 + i * 2
                    y_track, y_via = 5.075 + um / 1000, 8.300 + um / 1000
                    rows.append(f'(segment (start {x} {y_track:.6f}) (end {x + 0.5} {y_track:.6f}) '
                                '(width 0.15) (layer "F.Cu") (net "P"))')
                    rows.append(f'(via (at {x} {y_via:.6f}) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "P"))')
                    # Each probe is intentionally isolated. Account for all warnings too.
                    expected.append(("warning", "track_dangling", x, round(y_track, 6)))
                    expected.append(("warning", "via_dangling", x, round(y_via, 6)))
                    if tracks and um < 0:
                        expected.append(("error", "items_not_allowed", x, round(y_track, 6)))
                    if vias and um < 0:
                        expected.append(("error", "items_not_allowed", x, round(y_via, 6)))
                flags = f'(tracks {"not_allowed" if tracks else "allowed"}) (vias {"not_allowed" if vias else "allowed"})'
                for y in (5, 8):
                    rows.append(f'(zone (net 0) (layers "F.Cu" "B.Cu") (hatch edge 0.5) (keepout {flags} '
                                '(pads allowed) (copperpour allowed) (footprints allowed)) (fill (thermal_gap 0.5) '
                                f'(thermal_bridge_width 0.5)) (polygon (pts (xy 1 {y - 1}) (xy 29 {y - 1}) '
                                f'(xy 29 {y}) (xy 1 {y}))))')
                source.write_text("\n".join(rows) + ")", encoding="utf-8")
                write_pair_project(source)
                data = self.drc_report(source, "--severity-all")
                actual = [(v["severity"], v["type"], v["items"][0]["pos"]["x"], v["items"][0]["pos"]["y"])
                          for v in data["violations"]]
                self.assertCountEqual(expected, actual)

    def test_pair_in_rule_area_channel(self):
        pads = "".join(f'(footprint "T:{ref}" (layer "F.Cu") (at {x} 6) (property "Reference" "{ref}" '
                       '(at 0 0) (layer "F.Fab")) (attr smd) '
                       '(pad "1" smd rect (at 0 -0.25) (size 1.6 0.3) (layers "F.Cu") (net "PAIR_P")) '
                       '(pad "2" smd rect (at 0 0.25) (size 1.6 0.3) (layers "F.Cu") (net "PAIR_N")))\n'
                       for ref, x in (("U1", 5), ("J1", 25)))
        for half in (0.30, 0.34, 0.38, 0.40, 0.45):
            zones = "".join('(zone (net 0) (layers "F.Cu" "B.Cu") (hatch edge 0.5) '
                            '(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) '
                            '(copperpour allowed) (footprints allowed)) (fill (thermal_gap 0.5) '
                            f'(thermal_bridge_width 0.5)) (polygon (pts (xy 8 {a}) (xy 22 {a}) '
                            f'(xy 22 {b}) (xy 8 {b}))))\n' for a, b in ((1, 6 - half), (6 + half, 11)))
            text = ('(kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0") '
                    '(general (thickness 1.6)) (layers (0 "F.Cu" signal) (2 "B.Cu" signal) '
                    '(25 "Edge.Cuts" user) (35 "F.Fab" user))\n' + pads + zones +
                    '(gr_rect (start 0 0) (end 30 12) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")))')
            for mode in ("joint", "lead_and_follow"):
                with self.subTest(half=half, mode=mode), tempfile.TemporaryDirectory() as tmp:
                    tmp = Path(tmp)
                    source = tmp / "pair.kicad_pcb"
                    source.write_text(text, encoding="utf-8")
                    write_pair_project(source)
                    rt.export_for_routing(str(source), str(tmp / "pair.dsn"))
                    params = {"mode": mode, "pair_rules": [{"name": "PAIR", "width_um": 150, "gap_um": 150}]}
                    plan = {"schema_version": 1, "stages": [{"stage": "diff_pairs", "params": params},
                                                             {"stage": "verify"}]}
                    (tmp / "plan.json").write_text(json.dumps(plan), encoding="utf-8")
                    native = tmp / "native.kicad_pcb"
                    done = subprocess.run([ROUTER, "--input", str(tmp / "pair.dsn"), "--output", str(tmp / "pair.ses"),
                                           "--pcb-in", str(source), "--pcb-out", str(native), "--plan", str(tmp / "plan.json"),
                                           "--plan-report", str(tmp / "stages.json")], capture_output=True, text=True)
                    self.assertEqual(done.returncode, 0, done.stderr)
                    stage = json.loads((tmp / "stages.json").read_text(encoding="utf-8"))["stages"][0]
                    self.assertTrue(stage["pairs"][0]["ok"], stage)
                    rt.copy_project_rules(str(source), str(native))
                    self.assertEqual(self.drc(native), (collections.Counter(), 0))

    def test_pair_routes_across_the_fill_and_the_refilled_board_is_clean(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            source = tmp / "pair.kicad_pcb"
            source.write_text(board_text(), encoding="utf-8")
            board = pcbnew.LoadBoard(str(source))
            pcbnew.ZONE_FILLER(board).Fill(board.Zones())
            board.Save(str(source))
            self.assertEqual(source.read_text(encoding="utf-8").count("(filled_polygon"), 2)
            violations, unconnected = self.drc(source)
            self.assertEqual((violations.total(), unconnected), (0, 2))

            plan = {"schema_version": 1, "stages": [{"stage": "diff_pairs"}, {"stage": "route"}, {"stage": "verify"}]}
            (tmp / "plan.json").write_text(json.dumps(plan), encoding="utf-8")
            rt.export_for_routing(str(source), str(tmp / "pair.dsn"))
            done = subprocess.run([ROUTER, "--input", str(tmp / "pair.dsn"), "--output", str(tmp / "pair.ses"),
                                   "--pcb-in", str(source), "--pcb-out", str(tmp / "native.kicad_pcb"), "--plan", str(tmp / "plan.json"),
                                   "--plan-report", str(tmp / "stages.json")], capture_output=True, text=True)
            self.assertEqual(done.returncode, 0, done.stderr)
            stage = json.loads((tmp / "stages.json").read_text(encoding="utf-8"))["stages"][0]
            self.assertEqual([(p["name"], p["ok"]) for p in stage["pairs"]], [("USB", True)])

            # The board that the router writes, and the input board with the session.
            native = pcbnew.LoadBoard(str(tmp / "native.kicad_pcb"))
            pcbnew.ZONE_FILLER(native).Fill(native.Zones())
            session = pcbnew.LoadBoard(str(source))
            rt.apply_session(pcbnew, session, str(tmp / "pair.ses"))
            for name, board in (("native", native), ("session", session)):
                with self.subTest(output=name):
                    routed = tmp / f"{name}-filled.kicad_pcb"
                    board.Save(str(routed))
                    self.assertLessEqual({"USB_P", "USB_N"}, {t.GetNetname() for t in board.GetTracks()})
                    self.assertEqual(self.drc(routed), (collections.Counter(), 0))


if __name__ == "__main__":
    unittest.main()
