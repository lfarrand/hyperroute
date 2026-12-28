# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 593. A real KiCad export must preserve the air gap at Q12 pad 5."""
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import kicad_roundtrip as kr  # noqa: E402

try:
    import pcbnew
except ImportError:
    pcbnew = None

ROUTER = os.environ.get("KR_ROUTER", "")
LIVE = pcbnew is not None and shutil.which("kicad-cli") and os.path.isfile(ROUTER)

# The same 255 um notch, 100 um track and 31.799 um air gap as the SO-DIMM
# tester. The pad anchor fills the lower part of the pad only.
BOARD = """(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (5 "F.SilkS" user) (25 "Edge.Cuts" user))
  (gr_rect (start 183 125) (end 192 136) (stroke (width 0.1) (type default))
    (fill none) (layer "Edge.Cuts"))
  (footprint "Test:Notch" (layer "F.Cu") (at 187.870501 133.123 90)
    (property "Reference" "Q12" (at 0 0) (layer "F.SilkS"))
    (pad "5" smd custom (at 0.557 0 90) (size 1.725 2.235) (layers "F.Cu")
      (net "/Supply/12V_aux_fused") (options (clearance outline) (anchor rect))
      (primitives (gr_poly (pts (xy 0.6125 -1.195) (xy 1.3725 -1.195)
        (xy 1.3725 -0.7875) (xy 0.8625 -0.7875) (xy 0.8625 -0.5325)
        (xy 1.3725 -0.5325) (xy 1.3725 1.195) (xy 0.6125 1.195)) (width 0) (fill yes)))))
  (footprint "Test:Start" (layer "F.Cu") (at 187.1648 128)
    (property "Reference" "R1" (at 0 0) (layer "F.SilkS"))
    (pad "1" smd circle (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net "/Supply/12V_aux_fused")))
  (segment (start 187.1648 128) (end 187.1648 131.2126)
    (width 0.1) (layer "F.Cu") (net "/Supply/12V_aux_fused")))
"""


@unittest.skipUnless(LIVE or os.environ.get("KR_REQUIRE_LIVE") == "1", "needs KiCad with pcbnew and KR_ROUTER")
class ConcavePad(unittest.TestCase):
    def test_notch_is_open_before_routing_and_connected_after_import(self):
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "notch.kicad_pcb"
            path.write_text(BOARD, encoding="utf-8")
            settings = {"rule_severities": {"track_dangling": "error"},
                        "rules": {"min_clearance": 0.1, "min_track_width": 0.1}}
            rules = {"name": "Default", "clearance": 0.1, "track_width": 0.1,
                     "via_diameter": 0.6, "via_drill": 0.3}
            project = {"board": {"design_settings": settings},
                       "net_settings": {"classes": [rules], "meta": {"version": 4}}}
            path.with_suffix(".kicad_pro").write_text(json.dumps(project), encoding="utf-8")
            self.assertEqual(kr.drc(str(path))["violation_types"].get("track_dangling"), 1)
            for native in (False, True):
                with self.subTest(native=native):
                    out = Path(td) / ("native" if native else "dsn")
                    args = ["--pcb-in", str(out / path.name)] if native else []
                    row = kr.run(str(path), str(out), ROUTER, args)
                    dsn = (out / "notch.dsn").read_text(encoding="utf-8")
                    self.assertIn("HR_OUTLINE_V1_", dsn)
                    self.assertIn("187083.001 -131703.5", dsn)
                    self.assertIn("187338.001 -131703.5", dsn)
                    self.assertEqual(row["router_exit"], 0, row.get("router_stderr"))
                    self.assertEqual(row["drc"]["unconnected"], 0)
                    self.assertEqual(row["drc"]["violation_types"], {})
                    self.assertEqual(row["new_violations"], [])


if __name__ == "__main__":
    unittest.main()
