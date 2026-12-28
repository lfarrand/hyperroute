# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 592. Test the DSN rule check and its KiCad 10.0.9 failure cases."""
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import kicad_roundtrip as kr  # noqa: E402


# Each row must fail on its own, even without the other rules of the original project.
CASES = {
    "via_pair": ("clearance", """(condition "A.Type == 'via' && B.Type == 'via'")
        (constraint clearance (min 0.20mm))"""),
    "via_track": ("clearance", """(condition "(A.Type == 'track' && B.Type == 'via')"""
                  """ || (A.Type == 'via' && B.Type == 'track')") (constraint clearance (min 0.18mm))"""),
    "ground_layer": ("items_not_allowed", """(condition "A.Layer == 'In1.Cu' && A.NetName != 'GND'")
        (constraint disallow track)"""),
    "outer_gap": ("diff_pair_gap_out_of_range", """(layer outer)
        (constraint diff_pair_gap (min 0.1524mm) (opt 0.1524mm) (max 0.1524mm))"""),
    "ViaToPlaneClearance": ("hole_clearance", """(layer inner)
        (condition "A.Type == 'Zone'") (condition "B.Type == 'Via'")
        (constraint hole_clearance (min 0.25mm))"""),
    "SDI_D_inner": ("track_width", """(layer inner) (condition "A.NetClass == 'Default'")
        (constraint track_width (min 0.13mm) (opt 0.13mm) (max 0.13mm))"""),
}

# Four layers, two parallel outer tracks, a 0.20 mm inner track, and two vias.
# The via rings have a 0.17 mm gap. The inner track is 0.12 mm from the first
# ring and 0.22 mm from its hole. Two pads give the stripped board a real net.
BOARD = """(kicad_pcb (version 20260206) (generator "pcbnew")
  (general (thickness 1.6))
  (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal)
          (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user) (35 "F.Fab" user))
  (setup (pad_to_mask_clearance 0))
  (gr_rect (start 100 100) (end 120 120) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
  (footprint "T:R" (layer "F.Cu") (at 104 115)
    (property "Reference" "R1" (at 0 -2) (layer "F.Fab"))
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "SDI"))
    (pad "2" smd rect (at 12 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "SDI")))
  (segment (start 104 104) (end 116 104) (width 0.2) (layer "F.Cu") (net "TX_P"))
  (segment (start 104 104.45) (end 116 104.45) (width 0.2) (layer "F.Cu") (net "TX_N"))
  (segment (start 104 110) (end 116 110) (width 0.2) (layer "In1.Cu") (net "SDI"))
  (via (at 110 110.47) (size 0.5) (drill 0.3) (layers "F.Cu" "B.Cu") (net "GND"))
  (via (at 110 111.14) (size 0.5) (drill 0.3) (layers "F.Cu" "B.Cu") (net "VCC")))
"""


class Rules(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.board = Path(tmp.name) / "test.kicad_pcb"
        self.dru = self.board.with_suffix(".kicad_dru")
        self.out = self.board.parent / "out"

    def test_complex_projects(self):
        for folder, expected in (
            ("ducktop2-center", ("NextPCB via to via", "NextPCB via to track", "disallow track",
                                 "diff_pair_gap maximum", "track_width maximum")),
            ("latentred-switch-engine", ("ViaToPlaneClearance", "hole_clearance", "multiple conditions")),
            ("sdi-mipi-video-converter", ("SDI_D_inner", "track_width maximum")),
        ):
            with self.subTest(folder=folder):
                board, = (ROOT / "bench/corpus/complex" / folder).glob("*.kicad_pcb")
                with self.assertRaises(kr.UnsupportedDsnRule) as caught:
                    kr.project_rules(board, [])
                for token in (board.with_suffix(".kicad_dru").name, *expected):
                    self.assertIn(token, str(caught.exception))

    def test_limits_and_unreadable_rules(self):
        for constraint in ("diff_pair_gap (min 0.1mm)", "track_width (max 0.2mm)", "disallow via",
                           "clearance (min bad)", "clearance (min 0.1mm + 0.2mm)",
                           "hole_clearance (min 0.1mm) (min 0.3mm)"):
            self.dru.write_text(f"""(rule "bad" (condition "A.NetName == 'SDI'")
                (constraint {constraint}))""")
            with self.subTest(constraint=constraint), self.assertRaisesRegex(kr.UnsupportedDsnRule, "bad"):
                kr.project_rules(self.board)
        self.dru.write_text("(rule")
        with self.assertRaisesRegex(kr.UnsupportedDsnRule, "Cannot parse"):
            kr.project_rules(self.board)
        with mock.patch("builtins.open", side_effect=PermissionError("access denied")):
            with self.assertRaisesRegex(kr.UnsupportedDsnRule, "access denied"):
                kr.project_rules(self.board)
            with self.assertRaises(PermissionError):
                kr.custom_rule_floors(self.dru, surface_board=self.board)

    def test_floors_preferences_and_ignored_limits(self):
        self.dru.write_text("""(version 1)
            (rule "power" (layer inner) (condition "A.NetName == 'SDI'")
                (constraint track_width (min 0.15mm)) (constraint diff_pair_gap (opt 0.3mm)))
            (rule "off" (severity ignore) (constraint disallow track)
                (constraint track_width (max 0.1mm)))
            (rule "drill" (layer inner) (constraint hole_clearance (min 0.25mm)))""")
        self.assertEqual(kr.project_rules(self.board),
                         ["--hole-clearance-um", "250.0", "--net-width-um", "SDI=150.0"])

    def test_refusal_precedes_router_and_clears_previous_session(self):
        self.board.write_text(BOARD)
        self.out.mkdir()
        session = self.out / "test.ses"
        for name, (_, rule) in CASES.items():
            with self.subTest(name=name), mock.patch.object(kr, "run_tree") as router:
                session.write_text("stale")
                self.dru.write_text(f'(version 1)\n(rule "{name}" {rule})\n')
                with self.assertRaisesRegex(kr.UnsupportedDsnRule, name):
                    kr.run(str(self.board), str(self.out), "hyperroute", [], reader=kr.BoardReader(True))
                router.assert_not_called()
                self.assertFalse(session.exists())

    def test_surface_and_editor_cannot_bypass_the_check(self):
        self.board.write_text(BOARD)
        self.dru.write_text("""(version 1)
            (rule "inner" (layer inner) (condition "A.NetName == 'SDI'")
                (condition "B.Type == 'Via'") (constraint clearance (min 0.25mm)))""")
        with mock.patch.object(kr, "run_tree") as router:
            with self.assertRaisesRegex(kr.UnsupportedDsnRule, "multiple conditions"):
                kr.run(str(self.board), str(self.out), "hyperroute", ["--route-surface"], reader=kr.BoardReader(True))
            router.assert_not_called()
        with mock.patch.dict(os.environ, KR_NO_SWIG="0"), mock.patch.object(kr, "_pcbnew"), \
                mock.patch.object(kr, "export_for_routing", return_value=[]), mock.patch.object(kr, "run_router") as router:
            with self.assertRaisesRegex(kr.UnsupportedDsnRule, "multiple conditions"):
                kr.route_live(None, str(self.board), "hyperroute", str(self.out))
            router.assert_not_called()

    def test_live_kicad(self):
        if not shutil.which("kicad-cli") or kr.use_no_swig():
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("KiCad CLI and pcbnew are required")
            self.skipTest("requires KiCad CLI and pcbnew")
        self.assertEqual(kr._pcbnew().GetBuildVersion().split("-")[0], "10.0.9")
        self.board.write_text(BOARD)
        # The default KiCad class clearance of 0.20 mm masks the hole violation.
        self.board.with_suffix(".kicad_pro").write_text(json.dumps({
            "board": {"design_settings": {"rules": {"min_clearance": 0.1, "min_hole_clearance": 0.2}}},
            "net_settings": {"meta": {"version": 5}, "classes": [{"name": "Default", "clearance": 0.1}]},
        }))
        control = kr.drc(str(self.board))
        self.assertEqual(control["kicad_version"], "10.0.9")
        self.assertEqual(control["violation_types"], {})
        for name, (error, rule) in CASES.items():
            with self.subTest(name=name), mock.patch.object(kr, "run_tree") as router:
                self.dru.write_text(f'(version 1)\n(rule "{name}" {rule})\n')
                # Positive control. KiCad must catch the fault on the original copper.
                result = kr.drc(str(self.board))
                self.assertEqual(set(result["violation_types"]), {error}, result)
                with self.assertRaisesRegex(kr.UnsupportedDsnRule, name):
                    kr.run(str(self.board), str(self.out), "hyperroute", [])
                router.assert_not_called()
                self.assertFalse((self.out / "test.ses").exists())
                stripped = self.out / self.board.name
                self.assertTrue(kr.same_project_rules(str(self.board), str(stripped)))
                self.assertEqual(kr.drc(str(stripped))["violations"], 0)


if __name__ == "__main__":
    unittest.main()
