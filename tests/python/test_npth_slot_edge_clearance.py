# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 594. Copper must clear the milled wall of a non-plated slot."""
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import kicad_roundtrip as kr


BOARD = """(kicad_pcb (version 20260206) (generator "pcbnew")
  (general (thickness 1.6))
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
  (net 0 "") (net 1 "SIG")
  (gr_rect (start 90 90) (end 120 120) (stroke (width 0.1) (type solid))
    (fill no) (layer "Edge.Cuts"))
  (footprint "Fixture:Slot" (layer "F.Cu") (at 105 105)
    (property "Reference" "J1" (at 0 0) (layer "F.SilkS") (hide yes))
    (pad "" np_thru_hole oval (at 0 0) (size 0.88 0.53) (drill oval 0.88 0.53)
      (layers "*.Cu" "*.Mask") (uuid "00000594-0000-4000-8000-000000000001")))
  (footprint "Fixture:Test" (layer "F.Cu") (at 100 104.335)
    (property "Reference" "TP1" (at 0 0) (layer "F.SilkS") (hide yes))
    (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG")))
  (footprint "Fixture:Test" (layer "F.Cu") (at 110 104.335)
    (property "Reference" "TP2" (at 0 0) (layer "F.SilkS") (hide yes))
    (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG"))))
"""


class SlotClearance(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / "slot.kicad_pcb"
        self.path.write_text(BOARD, encoding="utf-8")
        self.rules(0.2, 0.4)

    def rules(self, hole, edge):
        rules = {"min_hole_clearance": hole, "min_copper_edge_clearance": edge}
        project = {"board": {"design_settings": {"rules": rules}}}
        self.path.with_suffix(".kicad_pro").write_text(json.dumps(project), encoding="utf-8")

    def export(self, no_swig):
        dsn = self.path.with_suffix(".dsn")
        kr.export_for_routing(str(self.path), str(dsn), reader=kr.BoardReader(no_swig=no_swig))
        return [line for line in dsn.read_text(encoding="utf-8").splitlines() if "HR_PAD_V1_" in line]

    def check_floors(self, no_swig):
        for hole, edge, local, expected in [(0.2, 0.4, 0, 400), (0, 0.4, 0, 400),
                                            (0.6, 0.4, 0, 600), (0.2, 0.4, 0.7, 700),
                                            (0, 0, 0, 0)]:
            with self.subTest(hole=hole, edge=edge, local=local):
                # pcbnew caches design settings by project path.
                self.path = self.path.with_name(f"slot-{hole}-{edge}-{local}.kicad_pcb")
                self.rules(hole, edge)
                self.path.write_text(BOARD.replace("(drill oval", f"(clearance {local}) (drill oval"),
                                     encoding="utf-8")
                records = self.export(no_swig)
                self.assertEqual(len(records), int(expected > 0))
                if expected:
                    self.assertIn(f'"({expected} - ', records[0])
                    self.assertIn("(path hole 530 ", records[0])
                    self.assertIn("104825 -105000", records[0])
                    self.assertIn("105175 -105000", records[0])

        self.path = self.path.with_name("land.kicad_pcb")
        self.rules(0.2, 0.4)
        land = BOARD.replace("(size 0.88 0.53)", "(size 1 0.65) (clearance 0.25)")
        self.path.write_text(land, encoding="utf-8")
        records = self.export(no_swig)
        self.assertEqual(len(records), 2)
        self.assertIn('"(400 - (path hole 530 ', records[0])
        self.assertIn(':land "(250 - (polygon ', records[1])
        self.assertNotIn("path hole", records[1])
        for control in (land.replace("np_thru_hole", "thru_hole"),
                        land.replace("drill oval 0.88 0.53", "drill 0.53")):
            self.path.write_text(control, encoding="utf-8")
            records = self.export(no_swig)
            self.assertEqual(len(records), 1)
            self.assertIn('"(250 - ', records[0])

    def test_no_swig(self):
        self.check_floors(True)

    def test_live(self):
        router = os.environ.get("KR_ROUTER")
        if not router or kr.use_no_swig():
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("The live slot test requires pcbnew and KR_ROUTER")
            self.skipTest("requires pcbnew and KR_ROUTER")
        # The straight 0.2 mm track leaves 0.30 mm to the slot wall.
        track = '(segment (start 100 104.335) (end 110 104.335) (width 0.2) (layer "F.Cu") (net 1))'
        self.path.write_text(BOARD.rstrip()[:-1] + track + ")", encoding="utf-8")
        self.assertEqual(kr.drc(str(self.path))["violation_types"].get("copper_edge_clearance"), 1)
        self.path.write_text(BOARD, encoding="utf-8")
        row = kr.run(str(self.path), str(self.path.parent / "out"), router, [])
        self.assertNotIn("error", row, row.get("router_stderr"))
        self.assertEqual(row["router"]["connections_routed"], 1)
        self.assertEqual(row["drc"]["unconnected"], 0)
        self.assertEqual(row["new_violations"], [])
        self.check_floors(False)


if __name__ == "__main__":
    unittest.main()
