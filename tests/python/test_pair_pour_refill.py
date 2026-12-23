# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 356: a pair crosses filled ground zones, and KiCad fills the zones again with no new DRC violation."""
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


@unittest.skipUnless((pcbnew and KICAD_CLI and ROUTER) or os.environ.get("KR_REQUIRE_LIVE") == "1",
                     "needs KiCad 10 and KR_ROUTER")
class PairPourRefill(unittest.TestCase):
    def drc(self, board):
        report = board.with_suffix(".drc.json")
        subprocess.run([KICAD_CLI, "pcb", "drc", "--format", "json", "--severity-error", "-o", str(report), str(board)],
                       check=True, capture_output=True)
        data = json.loads(report.read_text(encoding="utf-8"))
        return collections.Counter(v["type"] for v in data["violations"]), len(data["unconnected_items"])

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
