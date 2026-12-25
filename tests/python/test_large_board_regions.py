# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 231: the exporters send the pad holes and mask openings that KiCad checks.

The offline tests use the small region copies and the no-SWIG exporter. Where KiCad 10 is
installed, the live tests also compare the pcbnew exporter, reproduce each recorded error with
KiCad's DRC, and route each region with no new error.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(Path(__file__).resolve().parent)]
import kicad_noswig as ns  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402
from large_board_regions import FIXTURES, REGIONS  # noqa: E402

try:
    import pcbnew
except ImportError:
    pcbnew = None
KICAD_CLI = shutil.which("kicad-cli")
LIVE = pcbnew is not None and KICAD_CLI is not None


def records(dsn):
    """The hole records and the mask keepouts of a DSN: ({(floor, net, hole)}, [(name, rule)])."""
    holes = {m.groups() for m in re.finditer(
        r'\(constant HR_PAD_V1_\S+ "\((\S+) (\S+) \(path hole ([^)]*)\)\)"\)', dsn)}
    masks = sorted(m.groups() for m in re.finditer(
        r'\(keepout "(kr_graphic\|mask\|[^"]*)" \(polygon [^)]*\)( \(rule .*\))\)$', dsn, re.M))
    return holes, masks


def noswig_dsn(name, edit=lambda text: text, **options):
    board = FIXTURES / (name + ".kicad_pcb")
    return ns.export_dsn_text(edit(board.read_text(encoding="utf-8")), "region.dsn", board_path=str(board), **options)


HOLES = {
    "jetson-j2": {("220", "-", "3000 235331 -59490 235331 -59490"), ("220", "-", "3000 235331 -67890 235331 -67890")},
    "lpddr4-j1": {("250", "-", "800 133736.328 -130947.157 133736.328 -130947.157"),
                  ("250", "-", "800 138735.328 -130947.157 138735.328 -130947.157")},
    "polarfire-y5": set(),
    "kintex-vdc": set(),
}
Y5_NETS = ["+1V8", "+1V8", "GND", "/FPGA HSIO/PF_CLK"]
Y5_MASKS = sorted(("kr_graphic|mask|Y5|F.Mask|net=" + net.encode().hex(), " (rule (clearance 102))") for net in Y5_NETS)


class RegionExport(unittest.TestCase):
    def check(self, name, dsn):
        holes, masks = records(dsn)
        self.assertEqual(holes, HOLES[name])
        self.assertEqual(masks, Y5_MASKS if name == "polarfire-y5" else [])

    def test_fixtures_and_noswig_exports_carry_only_the_needed_records(self):
        self.assertEqual(set(HOLES), set(REGIONS))
        for name in REGIONS:
            with self.subTest(region=name):
                self.check(name, (FIXTURES / (name + ".dsn")).read_text(encoding="utf-8"))
                self.check(name, noswig_dsn(name))

    def test_a_custom_rule_can_raise_the_hole_clearance(self):
        # The plated J2 pads have a 300 um land ring and a 100 um copper clearance.
        self.assertEqual(len(records(noswig_dsn("jetson-j2", hole_clearance_um=400))[0]), 2)
        holes = records(noswig_dsn("jetson-j2", hole_clearance_um=401))[0]
        self.assertEqual(len(holes), 8)
        self.assertEqual({floor for floor, _, _ in holes}, {"401"})
        self.assertIn("VCC_IN".encode().hex(), {net for _, net, _ in holes})

    def test_project_rules_reach_the_exporter(self):
        with tempfile.TemporaryDirectory() as td:
            board = Path(td) / "region.kicad_pcb"
            for suffix in (".kicad_pcb", ".kicad_pro"):
                shutil.copyfile(FIXTURES / ("jetson-j2" + suffix), board.with_suffix(suffix))
            self.assertEqual(rt._project_hole_clearance_um(str(board)), 220)
            board.with_suffix(".kicad_dru").write_text(
                '(version 1)\n(rule "holes" (constraint hole_clearance (min 0.5mm)))\n', encoding="utf-8")
            self.assertEqual(rt._project_hole_clearance_um(str(board)), 500)
            self.assertEqual(rt._project_hole_clearance_um(str(Path(td) / "none.kicad_pcb")), 0)
            old = os.environ.get("KR_NO_SWIG")
            os.environ["KR_NO_SWIG"] = "1"
            try:
                _, dsn = rt.prepare(str(board), str(Path(td) / "out"))
                rt.export_for_routing(str(board), str(Path(td) / "keep.dsn"))
            finally:
                os.environ.pop("KR_NO_SWIG", None)
                if old is not None:
                    os.environ["KR_NO_SWIG"] = old
            for path in (Path(dsn), Path(td) / "keep.dsn"):
                self.assertEqual({floor for floor, _, _ in records(path.read_text(encoding="utf-8"))[0]}, {"500"})

    def test_an_unusual_land_always_sends_its_hole(self):
        def offset(text):
            return text.replace("(drill 1.8)", "(drill 1.8 (offset 0.3 0))", 1)

        def trapezoid(text):
            head, tail = text.split('(pad "2" thru_hole circle', 1)
            return head + '(pad "2" thru_hole trapezoid' + tail

        for edit in (offset, trapezoid):
            with self.subTest(edit=edit.__name__):
                self.assertNotEqual(noswig_dsn("jetson-j2", edit), noswig_dsn("jetson-j2"))
                self.assertEqual(len(records(noswig_dsn("jetson-j2", edit))[0]), 3)

    def test_mask_openings_follow_margin_tenting_and_permission(self):
        margin = re.compile(r"\s*\(solder_mask_margin [^)]*\)")

        def footprint_margin(text):
            text = margin.sub("", text)
            return re.sub(r'(\(property "Reference" "Y5")', r"(solder_mask_margin 0.102)\n\t\t\1", text, count=1)

        def untented(text):
            return re.sub(r"\(tenting\b(?:[^()]|\([^()]*\))*\)", "(tenting (front no) (back yes))", text, count=1)

        def tented_v9(text):
            return re.sub(r"\(tenting\b(?:[^()]|\([^()]*\))*\)", "(tenting front back)", text, count=1)

        def allowed(text):
            head, tail = text.split('(property "Reference" "Y5"', 1)
            return head + '(attr smd allow_soldermask_bridges)\n\t\t(property "Reference" "Y5"' + re.sub(
                r"\(attr [^)]*\)", "", tail, count=1)

        self.assertEqual(records(noswig_dsn("polarfire-y5", footprint_margin))[1], Y5_MASKS)
        self.assertEqual(records(noswig_dsn("polarfire-y5", lambda t: margin.sub("", t)))[1], [])
        self.assertEqual(records(noswig_dsn("polarfire-y5", tented_v9))[1], Y5_MASKS)
        self.assertEqual(records(noswig_dsn("polarfire-y5", allowed))[1], [])
        board = ns.parse_board(untented((FIXTURES / "polarfire-y5.kicad_pcb").read_text(encoding="utf-8")),
                               board_path=str(FIXTURES / "polarfire-y5.kicad_pcb"))
        self.assertFalse(board["design_settings"]["tent_vias_front"])
        self.assertTrue(board["design_settings"]["tent_vias_back"])
        board["design_settings"]["solder_mask_expansion_nm"] = 50000
        self.assertEqual({(e["clearance_um"], e["via_clearance_um"]) for e in ns._pad_mask_keepouts(board)},
                         {(102.0, 152.0)})

    def test_footprint_clearance_override_inherits_to_pads(self):
        pcb = """(kicad_pcb (version 20260206) (generator pcbnew)
  (general (thickness 1.6))
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
  (setup (pad_to_mask_clearance 0))
  (net 0 "")
  (net 1 "A")
  (net 2 "B")
  (gr_rect (start 0 0) (end 20 12) (stroke (width 0.1)) (fill none) (layer "Edge.Cuts"))
  (footprint "Test:JP" (layer "F.Cu") (at 10 6)
    (clearance 0.35)
    (property "Reference" "JP1" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "A") (uuid "23500000-0000-4000-8000-000000000401"))
    (pad "2" smd circle (at 3 0) (size 1 1) (layers "F.Cu") (net 2 "B") (clearance 0.5) (uuid "23500000-0000-4000-8000-000000000402"))
    (pad "3" smd circle (at 6 0) (size 1 1) (layers "F.Cu") (clearance 0.2) (uuid "23500000-0000-4000-8000-000000000403"))
  )
)
"""
        dsn = ns.export_dsn_text(pcb, "fp_clr.dsn")
        self.assertIn('(constant HR_PAD_V1_23500000-0000-4000-8000-000000000401 "(350 41 (circle 0 1000 10000 -6000))")', dsn)
        self.assertIn('(constant HR_PAD_V1_23500000-0000-4000-8000-000000000402 "(500 42 (circle 0 1000 13000 -6000))")', dsn)
        self.assertIn('(constant HR_PAD_V1_23500000-0000-4000-8000-000000000403 "(200 - (circle 0 1000 16000 -6000))")', dsn)


@unittest.skipUnless(LIVE or os.environ.get("KR_REQUIRE_LIVE") == "1", "requires pcbnew and kicad-cli")
class RegionLive(unittest.TestCase):
    def test_pcbnew_and_noswig_exports_agree(self):
        for name in REGIONS:
            with self.subTest(region=name), tempfile.TemporaryDirectory() as td:
                _, dsn = rt.prepare(str(FIXTURES / (name + ".kicad_pcb")), td)
                text = Path(dsn).read_text(encoding="utf-8")
                self.assertEqual(records(text), records(noswig_dsn(name)))
                self.assertEqual(records(text), records((FIXTURES / (name + ".dsn")).read_text(encoding="utf-8")))

    def drc(self, name, copper, td):
        """The DRC error types of a region copy with extra copper."""
        path = Path(td) / (name + ".kicad_pcb")
        text = (FIXTURES / path.name).read_text(encoding="utf-8").rstrip()
        self.assertTrue(text.endswith(")"))
        path.write_text(text[:-1] + copper + "\n)\n", encoding="utf-8")
        shutil.copyfile((FIXTURES / path.name).with_suffix(".kicad_pro"), path.with_suffix(".kicad_pro"))
        out = path.with_suffix(".json")
        subprocess.run([KICAD_CLI, "pcb", "drc", "--format", "json", "--severity-error", "--output", str(out), str(path)],
                       check=True, capture_output=True)
        return [v["type"] for v in json.loads(out.read_text(encoding="utf-8"))["violations"]]

    def test_kicad_reports_each_recorded_error(self):
        # The copper of the rejected sessions, from bench/history/large-boards/0001.
        cases = {
            "jetson-j2": ("hole_clearance", '(segment (start 237.0391 66.2402) (end 237.0391 70.8417) (width 0.1) '
                                            '(layer "B.Cu") (net "Net-(D65-C)"))'),
            "lpddr4-j1": ("hole_clearance", '(segment (start 139.2587 130.3307) (end 133.2031 130.3307) (width 0.1) '
                                            '(layer "In1.Cu") (net "Net-(J1-SHIELD)"))'),
            "polarfire-y5": ("solder_mask_bridge", '(via (at 199.4453 144.1179) (size 0.45) (drill 0.15) '
                                                   '(layers "F.Cu" "B.Cu") (net "/Bottom Connector/PCIE.TXD0_P"))'),
        }
        for name, (kind, copper) in cases.items():
            with self.subTest(region=name), tempfile.TemporaryDirectory() as td:
                before = self.drc(name, "", td)
                after = self.drc(name, copper, td)
                self.assertGreater(after.count(kind), before.count(kind))

    def test_each_region_routes_with_no_new_error(self):
        router = os.environ.get("KR_ROUTER")
        if not router:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("the live region routes require KR_ROUTER")
            self.skipTest("requires KR_ROUTER")
        for name in REGIONS:
            with self.subTest(region=name), tempfile.TemporaryDirectory() as td:
                row = rt.run(str(FIXTURES / (name + ".kicad_pcb")), td, router, [], keep_pours=False)
                self.assertIsNone(row.get("error"), row.get("router_stderr"))
                self.assertEqual(row["new_violations"], [])

    def test_item235_footprint_clearance_and_npth_live_drc(self):
        router = os.environ.get("KR_ROUTER")
        if not router:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("the live item 235 test requires KR_ROUTER")
            self.skipTest("requires KR_ROUTER")
        pcb_text = """(kicad_pcb (version 20260206) (generator pcbnew)
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (25 "Edge.Cuts" user)
  )
  (setup (pad_to_mask_clearance 0))
  (net 0 "")
  (net 1 "A")
  (net 2 "B")
  (gr_rect (start 0 0) (end 24 14) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
  (footprint "Test:JP" (layer "F.Cu") (at 10 7)
    (clearance 0.5)
    (property "Reference" "JP1" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.8) (layers "*.Cu") (net 1 "A") (uuid "23500000-0000-4000-8000-000000000501"))
    (pad "2" thru_hole circle (at 0 3.0) (size 1.4 1.4) (drill 0.8) (layers "*.Cu") (net 1 "A") (uuid "23500000-0000-4000-8000-000000000502"))
  )
  (footprint "Test:Hole" (layer "F.Cu") (at 15 7)
    (property "Reference" "H1" (at 0 0 0) (layer "F.SilkS"))
    (pad "" np_thru_hole circle (at 0 0) (size 1.0 1.0) (drill 1.0) (layers "*.Cu" "*.Mask") (uuid "23500000-0000-4000-8000-000000000503"))
  )
  (footprint "Test:R" (layer "F.Cu") (at 4 7)
    (property "Reference" "R1" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "B") (uuid "23500000-0000-4000-8000-000000000504"))
  )
  (footprint "Test:R" (layer "F.Cu") (at 20 7)
    (property "Reference" "R2" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "B") (uuid "23500000-0000-4000-8000-000000000505"))
  )
)
"""
        pro_text = json.dumps({
            "board": {"design_settings": {"rules": {"min_clearance": 0.15, "min_hole_clearance": 0.4}}},
            "net_settings": {"classes": [
                {"name": "Default", "clearance": 0.15, "track_width": 0.2, "via_diameter": 0.6, "via_drill": 0.3},
            ]},
        })
        with tempfile.TemporaryDirectory() as td:
            board = Path(td) / "item235.kicad_pcb"
            board.write_text(pcb_text, encoding="utf-8")
            board.with_suffix(".kicad_pro").write_text(pro_text, encoding="utf-8")
            # Both exporters must carry JP1's 0.5 mm footprint clearance and H1's 0.4 mm NPTH hole clearance.
            _, dsn_path = rt.prepare(str(board), str(Path(td) / "prep"))
            dsn_swig = Path(dsn_path).read_text(encoding="utf-8")
            dsn_noswig = ns.export_dsn_text(pcb_text, "item235.dsn", board_path=str(board), hole_clearance_um=400.0)
            for label, dsn_txt in (("pcbnew", dsn_swig), ("noswig", dsn_noswig)):
                with self.subTest(exporter=label):
                    self.assertIn("HR_PAD_V1_23500000-0000-4000-8000-000000000501", dsn_txt)
                    self.assertIn("HR_PAD_V1_23500000-0000-4000-8000-000000000503", dsn_txt)
            row = rt.run(str(board), str(Path(td) / "run"), router, [], keep_pours=False)
            self.assertIsNone(row.get("error"), row.get("router_stderr"))
            self.assertEqual(row["router_exit"], 0)
            self.assertEqual(row["new_violations"], [])
            self.assertEqual(row["drc"]["unconnected"], 0)


if __name__ == "__main__":
    unittest.main()
