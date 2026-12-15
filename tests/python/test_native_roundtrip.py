#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and live 29-board tests for tools/native_roundtrip_check.py (Plan Item 65, PR 3).

Covers:
  - Zero-SWIG guarantee (AST check that tools/native_roundtrip_check.py never imports pcbnew).
  - Offline synthetic KiCad 6 (20211014), KiCad 8 (20241229), and KiCad 10 (20260206)
    `.kicad_pcb` + `.kicad_pro` + `.kicad_dru` + `.dsn` round-trip and parity checks:
      * overlapping same-net USB-C pads (glasgow_revC J1 A4/B9 & A9/B4 pattern),
      * duplicate pad numbers vs DSN `@N` mangling and duplicate ref `_N` mangling,
      * footprint `<no net>` copper-graphic overlaps (esp_prog U2-2 / watchy AE1-1, AE1-2 pattern),
      * exact 2D shape intersection for pad-pad and copper-graphic-pad (no bbox false positives),
      * pad world position, full-board wiring, and effective `.kicad_pro` rule parity (and failure
        when a DSN footprint moves 40 mm, track moves 30 mm, or clearance shrinks 150 -> 10 um),
      * strict validation of complete suites (`--all-29`), requested `--dsn`/`--dsn-dir`, and
        `kicad-cli pcb drc` exit status + stale report cleanup,
      * cross-platform `find_kicad_python()` discovery and production C++ `src/kicad_pcb.cpp`
        cross-check via `kr_tests "[.kicad_pcb_dump]"`,
      * JSON report determinism (`schema_version == 1`) and zero local-path leaks.
  - Live 29-board corpus + KiCad 10.0.8 DRC & DSN parity check (skips cleanly when KiCad/demos
    are absent; fails instead of skipping when `KR_REQUIRE_LIVE=1`).
"""
import ast
import contextlib
import io
import json
import os
import re
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
sys.path.insert(0, TOOLS)

import native_roundtrip_check as nrc  # noqa: E402

REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"
KR_TESTS_EXE = os.environ.get("KR_TESTS", "")


def _make_kicad6_pcb():
    """KiCad 6 (20211014) numeric-net board with 2-space indent, bare `locked`, arcs, F&B.Cu, *.Cu."""
    return (
        '(kicad_pcb (version 20211014) (generator pcbnew)\n'
        '  # KiCad 6 comment preserved verbatim\n'
        '  (layers\n'
        '    (0 "F.Cu" signal)\n'
        '    (31 "B.Cu" signal)\n'
        '    (37 "F.SilkS" user "F.Silkscreen")\n'
        '    (36 "B.SilkS" user "B.Silkscreen")\n'
        '    (40 "Dwgs.User" user "User.Drawings")\n'
        '  )\n'
        '  (net 0 "")\n'
        '  (net 1 "SIG_A")\n'
        '  (net 2 "GND")\n'
        '  (footprint "Lib:U" (layer "F.Cu") (at 10 20 90) locked\n'
        '    (fp_text reference "U1" (at 0 -2) (layer "F.SilkS"))\n'
        '    (fp_text value "IC" (at 0 2) (layer "F.Fab"))\n'
        '    (fp_line (start -1 -1) (end 1 -1) (layer "F.SilkS") (width 0.12))\n'
        '    (pad "1" thru_hole oval locked (at 1 0 90) (size 1.6 1.0) (drill 0.6) (layers "*.Cu") (net 1 "SIG_A") (tstamp 00000001))\n'
        '    (pad "2" smd circle (at -1 0) (size 0.8 0.8) (layers "F&B.Cu") (net 2 "GND") (tstamp 00000002))\n'
        '    (pad "" np_thru_hole circle (at 0 2) (size 2.0 2.0) (drill 2.0) (layers "*.Cu") (net 0 ""))\n'
        '  )\n'
        '  (footprint "Lib:J" (layer "F.Cu") (at 30 20 180)\n'
        '    (fp_text reference "J1" (at 0 -2) (layer "B.SilkS"))\n'
        '    (pad "1" smd rect (at 0 0 270) (size 1.0 0.6) (layers "F.Cu") (net 1 "SIG_A"))\n'
        '    (pad "2" smd rect (at 2 0 45) (size 1.0 0.6) (layers "F.Cu") (net 2 "GND"))\n'
        '  )\n'
        '  (gr_line (start 0 0) (end 5 0) (layer "F.SilkS") (width 0.12))\n'
        '  (gr_line (start 0 1) (end 5 1) (layer "B.SilkS") (width 0.12))\n'
        '  (segment (start 10 19) (end 30 20) (width 0.2) (layer "F.Cu") (net 1) locked (tstamp 10000001))\n'
        '  (arc (start 10 21) (mid 20 22) (end 28 20) (width 0.2) (layer "F.Cu") (net 2) (tstamp 10000002))\n'
        '  (via (at 20 20) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) locked (tstamp 10000003))\n'
        ')\n'
    )


def _make_kicad6_pro():
    return json.dumps({
        "board": {"design_settings": {"rules": {"min_track_width": 0.15, "min_clearance": 0.12}}},
        "net_settings": {"classes": [{"name": "Default", "track_width": 0.2, "clearance": 0.15}]},
    })


def _make_kicad6_dsn(
    *,
    j1_x_um=30000.0,
    track_end_x_um=30000.0,
    clearance_um=150.0,
    include_wiring=True,
):
    wiring = (
        '  (wiring\n'
        f'    (wire (path F.Cu 200 10000 -19000 {track_end_x_um:g} -20000) (net "SIG_A"))\n'
        '    (wire (path F.Cu 200 10000 -21000 20000 -22000 28000 -20000) (net "GND"))\n'
        '    (via "Via[0-1]_600:300_um" 20000 -20000 (net "SIG_A"))\n'
        '  )\n'
    ) if include_wiring else '  (wiring)\n'
    return (
        '(pcb "syn6.dsn"\n'
        '  (parser (string_quote "))\n'
        '  (resolution um 10)\n'
        '  (unit um)\n'
        '  (structure\n'
        '    (layer F.Cu (type signal))\n'
        '    (layer B.Cu (type signal))\n'
        f'    (rule (width 200) (clearance {clearance_um:g}) (clearance 0 (type smd_smd)))\n'
        '  )\n'
        '  (placement\n'
        '    (component "Lib:U" (place U1 10000 -20000 front 90))\n'
        f'    (component "Lib:J" (place J1 {j1_x_um:g} -20000 front 180))\n'
        '  )\n'
        '  (library\n'
        '    (image "Lib:U" (pin "P1" 1 1000 0) (pin "P1" 2 -1000 0))\n'
        '    (image "Lib:J" (pin "P1" 1 0 0) (pin "P1" 2 2000 0))\n'
        '  )\n'
        '  (network\n'
        '    (net "SIG_A" (pins U1-1 J1-1))\n'
        '    (net "GND" (pins U1-2 J1-2))\n'
        f'    (class kicad_default "SIG_A" "GND" (rule (width 200) (clearance {clearance_um:g})))\n'
        '  )\n'
        + wiring
        + ')\n'
    )


def _make_kicad8_pcb():
    """KiCad 8 (20241229) board with CRLF, (locked yes)/(locked no), groups, keepouts, zones, die_length."""
    nl = "\r\n"
    return nl.join([
        '(kicad_pcb',
        '\t(version 20241229)',
        '\t(generator "pcbnew")',
        '\t(generator_version "8.0")',
        '\t(layers',
        '\t\t(0 "F.Cu" signal)',
        '\t\t(1 "In1.Cu" power)',
        '\t\t(2 "In2.Cu" signal)',
        '\t\t(31 "B.Cu" signal)',
        '\t\t(37 "F.SilkS" user "F.Silkscreen")',
        '\t\t(42 "User.Eco1" user)',
        '\t)',
        '\t(net 0 "")',
        '\t(net 1 "CLK_P")',
        '\t(net 2 "GND")',
        '\t(footprint "Lib:BGA"',
        '\t\t(locked yes)',
        '\t\t(layer "F.Cu")',
        '\t\t(at 20 20)',
        '\t\t(property "Reference" "U1" (at 0 -2 0) (layer "F.SilkS"))',
        '\t\t(pad "A1" smd circle (locked no) (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "CLK_P") (die_length 1.25))',
        '\t\t(pad "A2" smd circle (locked) (at 1 0) (size 0.4 0.4) (layers "In*.Cu" "F.Cu") (net 2 "GND"))',
        '\t)',
        '\t(group "GRP_CLK" (uuid "00000000-0000-4000-8000-000000000001") (members "a"))',
        '\t(zone (net 2) (net_name "GND") (layer "In1.Cu")',
        '\t\t(polygon (pts (xy 0 0) (xy 40 0) (xy 40 40) (xy 0 40)))',
        '\t\t(filled_polygon (layer "In1.Cu") (pts (xy 0 0) (xy 40 0) (xy 40 40) (xy 0 40)))',
        '\t)',
        '\t(zone (net 0) (net_name "") (layers "F.Cu" "B.Cu")',
        '\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))',
        '\t\t(polygon (pts (xy 5 5) (xy 10 5) (xy 10 10) (xy 5 10)))',
        '\t)',
        '\t(embedded_fonts no)',
        ')',
        '',
    ])


def _make_kicad10_pcb():
    """KiCad 10 (20260206) board with named nets, overlapping J1 USB-C pads, dup pads, & fp_cu_gfx."""
    return (
        '(kicad_pcb\n'
        '\t(version 20260206)\n'
        '\t(generator "pcbnew")\n'
        '\t(generator_version "10.0")\n'
        '\t(layers\n'
        '\t\t(0 "F.Cu" signal "top_copper")\n'
        '\t\t(2 "B.Cu" signal "bottom_copper")\n'
        '\t\t(5 "F.SilkS" user "F.Silkscreen")\n'
        '\t\t(39 "User.1" signal)\n'
        '\t)\n'
        '\t(footprint "Logo:ulx3s_logo"\n'
        '\t\t(layer "F.Cu")\n'
        '\t\t(at 5 5)\n'
        '\t\t(property "Reference" "EMARD" (at 0 0) (layer "F.SilkS"))\n'
        '\t\t(fp_poly (pts (xy 0 0) (xy 2 0) (xy 2 2) (xy 0 2)) (layer "F.SilkS"))\n'
        '\t)\n'
        '\t(footprint "USB:TypeC"\n'
        '\t\t(layer "F.Cu")\n'
        '\t\t(at 10 10)\n'
        '\t\t(property "Reference" "J-1" (at 0 -3) (layer "F.SilkS"))\n'
        '\t\t(pad "A4" smd roundrect (at -2.445 -4.045 270) (size 0.59 1.45) (layers "F.Cu") (net "/xVBUS"))\n'
        '\t\t(pad "B9" smd roundrect (at -2.445 -4.045 270) (size 0.59 1.45) (layers "F.Cu") (net "/xVBUS"))\n'
        '\t\t(pad "A9" smd roundrect (at 2.445 -4.045 270) (size 0.59 1.45) (layers "F.Cu") (net "/xVBUS"))\n'
        '\t\t(pad "B4" smd roundrect (at 2.445 -4.045 270) (size 0.59 1.45) (layers "F.Cu") (net "/xVBUS"))\n'
        '\t)\n'
        '\t(footprint "IC:QFN_Dup"\n'
        '\t\t(layer "F.Cu")\n'
        '\t\t(at 25 10)\n'
        '\t\t(property "Reference" "U1" (at 0 -3) (layer "F.SilkS"))\n'
        '\t\t(pad "57" smd rect (at -1 0) (size 0.5 0.5) (layers "F.Cu") (net "GND"))\n'
        '\t\t(pad "57" smd rect (at 1 0) (size 0.5 0.5) (layers "F.Cu") (net "GND"))\n'
        '\t\t(pad "1" smd rect (at 0 2) (size 0.5 0.5) (layers "F.Cu") (net "SIG\\"Q"))\n'
        '\t\t(pad "" smd rect (at 0 -2) (size 0.4 0.4) (layers "F.Cu") (net "GND"))\n'
        '\t)\n'
        '\t(footprint "Reg:SOT"\n'
        '\t\t(layer "F.Cu")\n'
        '\t\t(at 40 10)\n'
        '\t\t(property "Reference" "U2" (at 0 -3) (layer "F.SilkS"))\n'
        '\t\t(pad "2" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net "SIG\\"Q"))\n'
        '\t\t(fp_poly (pts (xy -0.8 -0.8) (xy 0.8 -0.8) (xy 0.8 0.8) (xy -0.8 0.8)) (stroke (width 0.1)) (layer "F.Cu"))\n'
        '\t)\n'
        '\t(footprint "Ant:Meander"\n'
        '\t\t(layer "F.Cu")\n'
        '\t\t(at 55 10)\n'
        '\t\t(property "Reference" "AE1" (at 0 -3) (layer "F.SilkS"))\n'
        '\t\t(pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net "ANT_FEED"))\n'
        '\t\t(pad "2" smd rect (at 2 0) (size 0.5 0.5) (layers "F.Cu") (net "GND"))\n'
        '\t\t(fp_line (start 0 0) (end 2 0) (width 0.2) (layer "F.Cu"))\n'
        '\t\t(fp_circle (center 2 0) (end 2.3 0) (fill solid) (layer "F.Cu"))\n'
        '\t\t(fp_rect (start -0.2 -0.2) (end 0.2 0.2) (fill solid) (layer "F.Cu"))\n'
        '\t)\n'
        '\t(footprint "TP:TestPoint"\n'
        '\t\t(layer "F.Cu")\n'
        '\t\t(at 60 10)\n'
        '\t\t(property "Reference" "TP4" (at 0 -2) (layer "F.SilkS"))\n'
        '\t\t(pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net "GND"))\n'
        '\t)\n'
        '\t(footprint "TP:TestPoint"\n'
        '\t\t(layer "F.Cu")\n'
        '\t\t(at 62 10)\n'
        '\t\t(property "Reference" "TP4" (at 0 -2) (layer "F.SilkS"))\n'
        '\t\t(pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net "GND"))\n'
        '\t)\n'
        '\t(segment (start 10 10) (end 25 10) (width 0.2) (layer "F.Cu") (net "/xVBUS") (uuid "11111111-1111-4111-8111-111111111111"))\n'
        '\t(embedded_fonts no)\n'
        ')\n'
    )


def _make_kicad10_dsn():
    return (
        '(pcb "syn10.dsn"\n'
        '  (parser (string_quote "))\n'
        '  (resolution um 10)\n'
        '  (unit um)\n'
        '  (structure\n'
        '    (layer top_copper (type signal))\n'
        '    (layer bottom_copper (type signal))\n'
        '    (rule (width 200) (clearance 150))\n'
        '  )\n'
        '  (placement\n'
        '    (component "USB:TypeC" (place "J-1" 10000 -10000 front 0))\n'
        '    (component "IC:QFN_Dup" (place U1 25000 -10000 front 0))\n'
        '    (component "Reg:SOT" (place U2 40000 -10000 front 0))\n'
        '    (component "Ant:Meander" (place AE1 55000 -10000 front 0))\n'
        '    (component "TP:TestPoint" (place TP4 60000 -10000 front 0) (place TP4_1 62000 -10000 front 0))\n'
        '  )\n'
        '  (library\n'
        '    (image "USB:TypeC"\n'
        '      (pin "P" A4 -2445 4045) (pin "P" B9 -2445 4045)\n'
        '      (pin "P" A9 2445 4045) (pin "P" B4 2445 4045)\n'
        '    )\n'
        '    (image "IC:QFN_Dup" (pin "P" 57 -1000 0) (pin "P" 57@1 1000 0) (pin "P" 1 0 -2000))\n'
        '    (image "Reg:SOT" (pin "P" 2 0 0))\n'
        '    (image "Ant:Meander" (pin "P" 1 0 0) (pin "P" 2 2000 0))\n'
        '    (image "TP:TestPoint" (pin "P" 1 0 0))\n'
        '  )\n'
        '  (network\n'
        '    (net "/xVBUS" (pins "J-1"-"A4" "J-1"-B9 J-1-"A9" J-1-B4))\n'
        '    (net "GND" (pins U1-57 U1-57@1 AE1-2 TP4-1 TP4_1-1))\n'
        '    (net "SIG\'\'Q" (pins U1-1 U2-2))\n'
        '    (net "ANT_FEED" (pins AE1-1))\n'
        '    (net @:no_net_0)\n'
        '    (class kicad_default "/xVBUS" "GND" (rule (width 200) (clearance 150)))\n'
        '  )\n'
        '  (wiring)\n'
        ')\n'
    )


class ZeroSwigTests(unittest.TestCase):
    def test_tool_has_zero_pcbnew_imports(self):
        src_path = os.path.join(TOOLS, "native_roundtrip_check.py")
        with open(src_path, encoding="utf-8") as f:
            tree = ast.parse(f.read(), filename=src_path)
        for node in ast.walk(tree):
            if isinstance(node, ast.Import):
                for alias in node.names:
                    self.assertNotEqual(alias.name.split(".")[0], "pcbnew")
            elif isinstance(node, ast.ImportFrom):
                self.assertNotEqual((node.module or "").split(".")[0], "pcbnew")


class OfflineSyntheticSchemaAndParityTests(unittest.TestCase):
    def test_kicad6_bare_locked_and_full_wiring_dsn_parity(self):
        raw = _make_kicad6_pcb()
        pro = _make_kicad6_pro()
        dru = '(version 1)\n(rule "tight_clearance" (constraint clearance (min 0.12mm)))\n'
        native = nrc.extract_native_board(raw, board_name="syn6", pro_text=pro, dru_text=dru)
        self.assertEqual(native["format_version"], 20211014)
        self.assertFalse(native["uses_named_nets"])
        self.assertEqual(native["copper_layers"], ["F.Cu", "B.Cu"])
        self.assertEqual(native["user_layers"], ["Dwgs.User"])
        self.assertEqual(native["counts"]["locked_bare"], 4)
        self.assertEqual(native["counts"]["arcs"], 1)
        self.assertEqual(native["counts"]["vias"], 1)
        self.assertTrue(native["rules"]["project"]["has_project"])
        self.assertEqual(native["rules"]["dru"]["rule_names"], ["tight_clearance"])

        rt, restored = nrc.verify_lossless_roundtrip(raw, native)
        self.assertTrue(rt["zero_edit_byte_identical"])
        self.assertTrue(rt["synthetic_segment_parsed"])
        self.assertTrue(rt["add_remove_byte_identical"])
        self.assertTrue(rt["silkscreen_preserved"])
        self.assertEqual(restored, raw)

        dsn = nrc.extract_dsn_summary(_make_kicad6_dsn())
        cmp_res = nrc.compare_native_vs_dsn(native, dsn)
        self.assertTrue(cmp_res["overall_ok"])
        self.assertTrue(cmp_res["copper_layer_parity_ok"])
        self.assertTrue(cmp_res["net_parity_ok"])
        self.assertTrue(cmp_res["pad_parity_ok"])
        self.assertTrue(cmp_res["pad_position_parity_checked"])
        self.assertTrue(cmp_res["pad_position_parity_ok"])
        self.assertAlmostEqual(cmp_res["max_pad_pos_delta_um"], 0.0)
        self.assertTrue(cmp_res["existing_copper"]["wiring_parity_checked"])
        self.assertTrue(cmp_res["existing_copper"]["wiring_parity_ok"])
        self.assertTrue(cmp_res["rules"]["rules_parity_checked"])
        self.assertTrue(cmp_res["rules"]["rules_parity_ok"])

    def test_parity_catches_moved_footprint_moved_track_and_shrunk_clearance(self):
        """Regression for review #2: moving DSN footprint 40 mm, track 30 mm, or clearance 150->10 um fails."""
        with tempfile.TemporaryDirectory() as d:
            pcb_path = os.path.join(d, "syn6.kicad_pcb")
            pro_path = os.path.join(d, "syn6.kicad_pro")
            with open(pcb_path, "w", encoding="utf-8", newline="") as f:
                f.write(_make_kicad6_pcb())
            with open(pro_path, "w", encoding="utf-8", newline="") as f:
                f.write(_make_kicad6_pro())

            cases = [
                ("moved_fp_40mm", _make_kicad6_dsn(j1_x_um=70000.0), "pad_position_parity_ok"),
                ("moved_track_30mm", _make_kicad6_dsn(track_end_x_um=60000.0), "wiring"),
                ("shrunk_clearance", _make_kicad6_dsn(clearance_um=10.0), "rules"),
            ]
            for tag, bad_dsn, which in cases:
                with self.subTest(case=tag):
                    dsn_path = os.path.join(d, f"{tag}.dsn")
                    with open(dsn_path, "w", encoding="utf-8", newline="") as f:
                        f.write(bad_dsn)
                    row = nrc.check_board(pcb_path, dsn_path=dsn_path)
                    self.assertFalse(row["ok"], f"{tag} must fail parity")
                    self.assertFalse(row["dsn_parity"]["overall_ok"])
                    if which == "pad_position_parity_ok":
                        self.assertFalse(row["dsn_parity"]["pad_position_parity_ok"])
                        self.assertGreater(row["dsn_parity"]["max_pad_pos_delta_um"], 39000.0)
                    elif which == "wiring":
                        self.assertFalse(row["dsn_parity"]["existing_copper"]["wiring_parity_ok"])
                    elif which == "rules":
                        self.assertFalse(row["dsn_parity"]["rules"]["rules_parity_ok"])
                    buf = io.StringIO()
                    with contextlib.redirect_stdout(buf):
                        rc = nrc.main(["--pcb", pcb_path, "--dsn", dsn_path, "--strict"])
                    self.assertEqual(rc, 1)

            # Stripped DSN is explicitly marked unchecked rather than equivalent.
            stripped_dsn = os.path.join(d, "stripped.dsn")
            with open(stripped_dsn, "w", encoding="utf-8", newline="") as f:
                f.write(_make_kicad6_dsn(include_wiring=False))
            row_s = nrc.check_board(pcb_path, dsn_path=stripped_dsn)
            self.assertFalse(row_s["dsn_parity"]["existing_copper"]["wiring_parity_checked"])
            self.assertIsNone(row_s["dsn_parity"]["existing_copper"]["wiring_parity_ok"])
            self.assertEqual(row_s["dsn_parity"]["existing_copper"]["wiring_unchecked_reason"], "stripped_dsn")

    def test_exact_shape_overlap_rejects_bbox_false_positives(self):
        """Regressions for review #7 (diagonal fp_line & unfilled rect/circle) and #8 (disjoint circles)."""
        pcb_text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
            '\t(layers (0 "F.Cu" signal) (2 "B.Cu" signal))\n'
            '\t(footprint "Test:ExactShapes" (layer "F.Cu") (at 10 10)\n'
            '\t\t(property "Reference" "U1")\n'
            # Review #8: two 1 mm circles at (0, 0) and (0.8, 0.8) mm -> overlapping bboxes, disjoint circles!
            '\t\t(pad "C1" smd circle (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net "GND"))\n'
            '\t\t(pad "C2" smd circle (at 0.8 0.8) (size 1.0 1.0) (layers "F.Cu") (net "GND"))\n'
            # Truly overlapping oval + circle on same net
            '\t\t(pad "O1" smd oval (at 5 0) (size 1.6 0.6) (layers "F.Cu") (net "VCC"))\n'
            '\t\t(pad "O2" smd circle (at 5.6 0) (size 0.6 0.6) (layers "F.Cu") (net "VCC"))\n'
            # Review #7: diagonal fp_line (10,0)->(12,2) near small pad at (10,2) -> bbox overlaps, copper disjoint!
            '\t\t(pad "L1" smd rect (at 10 2) (size 0.4 0.4) (layers "F.Cu") (net "SIG1"))\n'
            '\t\t(fp_line (start 10 0) (end 12 2) (stroke (width 0.15)) (layer "F.Cu"))\n'
            # Review #7: unfilled fp_rect and unfilled fp_circle enclosing interior pads -> no copper touch!
            '\t\t(pad "R1" smd rect (at 16 0) (size 0.4 0.4) (layers "F.Cu") (net "SIG2"))\n'
            '\t\t(fp_rect (start 14 -2) (end 18 2) (stroke (width 0.1)) (fill none) (layer "F.Cu"))\n'
            '\t\t(pad "K1" smd circle (at 22 0) (size 0.4 0.4) (layers "F.Cu") (net "SIG3"))\n'
            '\t\t(fp_circle (center 22 0) (end 24 0) (stroke (width 0.1)) (fill none) (layer "F.Cu"))\n'
            # Touching fp_arc on pad A1 -> confirmed overlap!
            '\t\t(pad "A1" smd rect (at 28 1) (size 0.4 0.4) (layers "F.Cu") (net "SIG4"))\n'
            '\t\t(fp_arc (start 27 0) (mid 28 1) (end 29 0) (stroke (width 0.15)) (layer "F.Cu"))\n'
            '\t)\n'
            ')\n'
        )
        native = nrc.extract_native_board(pcb_text, board_name="exact_shapes")
        pad_overlaps = {(o["pad_a"], o["pad_b"]) for o in native["structural_features"]["overlapping_same_net_pads"]}
        self.assertNotIn(("U1-C1", "U1-C2"), pad_overlaps)
        self.assertIn(("U1-O1", "U1-O2"), pad_overlaps)

        gfx_overlaps = {(g["ref"], g["pad"]) for g in native["structural_features"]["footprint_copper_graphic_overlaps"]}
        self.assertNotIn(("U1", "L1"), gfx_overlaps)
        self.assertNotIn(("U1", "R1"), gfx_overlaps)
        self.assertNotIn(("U1", "K1"), gfx_overlaps)
        self.assertIn(("U1", "A1"), gfx_overlaps)

    def test_kicad8_crlf_locked_yes_groups_keepouts_zones_and_die_length(self):
        raw = _make_kicad8_pcb()
        native = nrc.extract_native_board(raw, board_name="syn8")
        self.assertEqual(native["format_version"], 20241229)
        self.assertEqual(native["counts"]["locked_yes_no"], 2)
        self.assertEqual(native["counts"]["groups"], 1)
        self.assertEqual(native["counts"]["pour_zones"], 1)
        self.assertEqual(native["counts"]["keepout_zones"], 1)
        self.assertEqual(native["counts"]["filled_polygons"], 1)
        self.assertEqual(native["counts"]["die_length_pads"], 1)
        self.assertEqual(native["user_layers"], ["User.Eco1"])

        rt, restored = nrc.verify_lossless_roundtrip(raw, native)
        self.assertTrue(rt["zero_edit_byte_identical"])
        self.assertTrue(rt["add_remove_byte_identical"])
        self.assertTrue(rt["silkscreen_preserved"])
        self.assertIn("\r\n", restored)
        self.assertEqual(restored, raw)

    def test_kicad10_overlapping_pads_duplicate_at_mangling_and_fp_copper_graphics(self):
        raw = _make_kicad10_pcb()
        native = nrc.extract_native_board(raw, board_name="syn10")
        self.assertEqual(native["format_version"], 20260206)
        self.assertTrue(native["uses_named_nets"])

        overlaps = native["structural_features"]["overlapping_same_net_pads"]
        pairs = {(o["pad_a"], o["pad_b"], o["coincident"]) for o in overlaps}
        self.assertIn(("J-1-A4", "J-1-B9", True), pairs)
        self.assertIn(("J-1-A9", "J-1-B4", True), pairs)

        dups = native["structural_features"]["duplicate_pad_numbers"]
        self.assertEqual(dups, [{"ref": "U1", "pad_number": "57", "count": 2}])

        gfx_ov = {(g["ref"], g["pad"], g["layer"]) for g in native["structural_features"]["footprint_copper_graphic_overlaps"]}
        self.assertIn(("U2", "2", "F.Cu"), gfx_ov)
        self.assertIn(("AE1", "1", "F.Cu"), gfx_ov)
        self.assertIn(("AE1", "2", "F.Cu"), gfx_ov)

        rt, restored = nrc.verify_lossless_roundtrip(raw, native)
        self.assertTrue(rt["zero_edit_byte_identical"])
        self.assertTrue(rt["add_remove_byte_identical"])
        self.assertTrue(rt["silkscreen_preserved"])
        self.assertGreaterEqual(rt["top_silkscreen_items"], 6)
        self.assertEqual(restored, raw)

        dsn = nrc.extract_dsn_summary(_make_kicad10_dsn())
        cmp_res = nrc.compare_native_vs_dsn(native, dsn)
        self.assertTrue(cmp_res["overall_ok"])
        self.assertTrue(cmp_res["copper_layer_parity_ok"])
        self.assertTrue(cmp_res["net_parity_ok"])
        self.assertTrue(cmp_res["pad_parity_ok"])
        self.assertTrue(cmp_res["pad_position_parity_ok"])
        self.assertFalse(cmp_res["rules"]["rules_parity_checked"])
        self.assertIsNone(cmp_res["rules"]["rules_parity_ok"])
        self.assertEqual(cmp_res["native_unnumbered_net_pads"], 1)
        self.assertEqual(cmp_res["existing_copper"]["wiring_mode"], "stripped_dsn")
        sd = cmp_res["structural_deltas"]
        self.assertEqual(sd["dsn_at_mangled_pin_count"], 1)
        self.assertEqual(sd["dsn_at_mangled_pins_sample"], ["U1-57@1"])
        self.assertEqual(sd["native_duplicate_pad_extra_entries"], 1)
        self.assertEqual(sd["dsn_duplicate_ref_mangled_count"], 1)
        self.assertEqual(sd["dsn_duplicate_ref_mangled_pins"], ["TP4_1-1"])
        self.assertEqual(sd["dsn_synthetic_no_nets"], ["@:no_net_0"])
        self.assertEqual(sd["overlapping_same_net_pad_pairs"], 2)
        self.assertEqual(sd["footprint_copper_graphic_overlaps_count"], 3)
        self.assertEqual(native["copper_layers"], ["F.Cu", "B.Cu"])
        self.assertEqual(native["user_layers"], ["User.1"])

    def test_dsn_mismatch_detection_and_unit_scales(self):
        self.assertAlmostEqual(nrc._unit_to_um("mm"), 1000.0)
        self.assertAlmostEqual(nrc._unit_to_um("mil"), 25.4)
        self.assertAlmostEqual(nrc._unit_to_um("inch"), 25400.0)
        self.assertAlmostEqual(nrc._unit_to_um("unknown"), 1.0)

        native = nrc.extract_native_board(_make_kicad6_pcb(), board_name="syn6")
        bad_dsn = nrc.extract_dsn_summary(
            '(pcb "bad.dsn" (parser (string_quote ")) (resolution um 1)\n'
            '  (structure (layer F.Cu (type signal)) (layer B.Cu (type signal)))\n'
            '  (placement (component "C" (place U1 0 0 front 0) (place J1 0 0 front 0)))\n'
            '  (network (net "SIG_A" (pins U1-1 U1-99)) (net "EXTRA_NET" (pins J1-2)))\n'
            ')\n'
        )
        cmp_res = nrc.compare_native_vs_dsn(native, bad_dsn)
        self.assertFalse(cmp_res["overall_ok"])
        self.assertFalse(cmp_res["net_parity_ok"])
        self.assertEqual(cmp_res["only_native_nets"], ["GND"])
        self.assertEqual(cmp_res["only_dsn_nets"], ["EXTRA_NET"])
        self.assertFalse(cmp_res["pad_parity_ok"])
        self.assertEqual(len(cmp_res["pad_mismatches"]), 1)

    def test_parser_and_editor_error_branches(self):
        for bad in ("", "bare", "(a (b)", "(a))", '(a "unterm)', '(a "bad\\', "(a) (b)", '(a) x'):
            with self.assertRaises(ValueError):
                nrc.parse_kicad_sexpr(bad)
        with self.assertRaises(ValueError):
            nrc.extract_native_board("(not_a_pcb)", board_name="bad")
        for bad_dsn in ("", "bare", "(pcb", "(pcb))", '(pcb "unterm)'):
            with self.assertRaises(ValueError):
                nrc.parse_dsn_sexpr(bad_dsn)
        with self.assertRaises(ValueError):
            nrc.extract_dsn_summary("(not_pcb)")

        root = nrc.parse_kicad_sexpr("(kicad_pcb (version 20260206))")
        with self.assertRaises(IndexError):
            nrc.apply_kicad_edits("(kicad_pcb (version 20260206))", root, remove_top_level_indices=(0,))
        with self.assertRaises(IndexError):
            nrc.apply_kicad_edits("(kicad_pcb (version 20260206))", root, remove_top_level_indices=(99,))
        self.assertEqual(nrc.quote_kicad_string('a"b\\c\n\r\t'), '"a\\"b\\\\c\\n\\r\\t"')

    def test_drc_stale_report_and_nonzero_exit_rejected(self):
        """Regression for review #1: stale drc.json + non-zero kicad-cli returncode must raise."""
        with tempfile.TemporaryDirectory() as d:
            stale = os.path.join(d, "drc.json")
            with open(stale, "w", encoding="utf-8") as f:
                json.dump({"violations": [], "unconnected_items": []}, f)
            # Case A: kicad-cli exits 1 and writes nothing -> stale file was unlinked and RuntimeError raised.
            with mock.patch.object(nrc, "_run_cmd", return_value=mock.Mock(returncode=1, stdout="", stderr="load error")):
                with self.assertRaises(RuntimeError):
                    nrc.run_kicad_drc("fake-cli", "board.kicad_pcb", stale)
            self.assertFalse(os.path.exists(stale))

            # Case B: kicad-cli writes JSON but exits non-zero -> still raises RuntimeError!
            def write_and_fail(cmd, timeout=180.0, env=None):
                out_idx = cmd.index("--output") + 1
                with open(cmd[out_idx], "w", encoding="utf-8") as fout:
                    json.dump({"violations": [], "unconnected_items": []}, fout)
                return mock.Mock(returncode=2, stdout="", stderr="drc crash")

            with mock.patch.object(nrc, "_run_cmd", side_effect=write_and_fail):
                with self.assertRaises(RuntimeError):
                    nrc.run_kicad_drc("fake-cli", "board.kicad_pcb", stale)

    def test_strict_suite_completeness_and_requested_dsn_validation(self):
        """Regressions for review #3 (--all-29 incomplete suite) and #4 (missing --dsn / --dsn-dir)."""
        with tempfile.TemporaryDirectory() as d:
            pcb1 = os.path.join(d, "b1.kicad_pcb")
            pcb2 = os.path.join(d, "b2.kicad_pcb")
            dsn1 = os.path.join(d, "b1.dsn")
            empty_dir = os.path.join(d, "empty")
            os.makedirs(empty_dir, exist_ok=True)
            with open(pcb1, "w", encoding="utf-8") as f:
                f.write(_make_kicad10_pcb())
            with open(pcb2, "w", encoding="utf-8") as f:
                f.write(_make_kicad10_pcb())
            with open(dsn1, "w", encoding="utf-8") as f:
                f.write(_make_kicad10_dsn())

            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                # Review #3: missing demos under --all-29 --strict fails with exit 2 (never silently passes)
                self.assertEqual(nrc.main(["--all-29", "--demos-dir", empty_dir, "--strict"]), 2)
                self.assertEqual(nrc.main(["--krt", "--krt-dir", empty_dir, "--strict"]), 2)
                self.assertEqual(nrc.main(["--pcb", os.path.join(d, "missing.kicad_pcb")]), 2)
                # Review #4: nonexistent --dsn, --dsn with 2 boards, or missing <board>.dsn under --dsn-dir fail
                self.assertEqual(nrc.main(["--pcb", pcb1, "--dsn", os.path.join(d, "nope.dsn")]), 2)
                self.assertEqual(nrc.main(["--pcb", pcb1, "--pcb", pcb2, "--dsn", dsn1]), 2)
                self.assertEqual(nrc.main(["--pcb", pcb1, "--pcb", pcb2, "--dsn-dir", d, "--strict"]), 2)
                self.assertEqual(nrc.main(["--pcb", pcb1, "--kr-tests", os.path.join(d, "no_kr_tests")]), 2)
            with self.assertRaises(FileNotFoundError):
                nrc.check_board(pcb1, dsn_path=os.path.join(d, "nope.dsn"))

    def test_cross_platform_find_kicad_python_probe(self):
        """Regression for review #6: find_kicad_python discovers Linux/macOS/Windows interpreters."""
        fake_linux = "/usr/bin/python3"
        with mock.patch.object(nrc.os.path, "isfile", side_effect=lambda p: p == fake_linux), \
             mock.patch.object(nrc.shutil, "which", return_value=fake_linux), \
             mock.patch.object(nrc, "_python_can_export_dsn", side_effect=lambda p: p == fake_linux):
            self.assertEqual(nrc.find_kicad_python(), fake_linux)
        with mock.patch.object(nrc.os.path, "isfile", return_value=False), \
             mock.patch.object(nrc.shutil, "which", return_value=None):
            self.assertIsNone(nrc.find_kicad_python())

    def test_cpp_crosscheck_passes_and_catches_pad_transform_regression(self):
        """Regression for review #9: cross_check_cpp_parser verifies C++ facts and catches pad drift."""
        with tempfile.TemporaryDirectory() as d:
            pcb_path = os.path.join(d, "syn10.kicad_pcb")
            with open(pcb_path, "w", encoding="utf-8", newline="") as f:
                f.write(_make_kicad10_pcb())
            native = nrc.extract_native_board(_make_kicad10_pcb(), board_name="syn10")

            good_cpp = {
                "format_version": native["format_version"],
                "uses_named_nets": native["uses_named_nets"],
                "zero_edit_byte_identical": True,
                "add_remove_byte_identical": True,
                "copper_layers": native["copper_layers"],
                "counts": {
                    "footprints": native["counts"]["footprints"],
                    "segments": native["counts"]["segments"],
                    "vias": native["counts"]["vias"],
                    "zones": native["counts"]["pour_zones"] + native["counts"]["keepout_zones"],
                },
                "pads": [
                    {
                        "ref": p["ref"], "pad": p["pad_number"], "net": p["net_name"],
                        "x_um": p["x_um"], "y_um": p["y_um"], "locked": p["locked"],
                    }
                    for p in native["_pads"]
                ],
            }

            def fake_cpp_ok(cmd, timeout=120.0, env=None):
                with open(env["KR_DUMP_PCB_OUT"], "w", encoding="utf-8") as fout:
                    json.dump(good_cpp, fout)
                return mock.Mock(returncode=0, stdout="", stderr="")

            with mock.patch.object(nrc, "_run_cmd", side_effect=fake_cpp_ok):
                res_ok = nrc.cross_check_cpp_parser("fake_kr_tests", pcb_path, native, d, "syn10")
            self.assertTrue(res_ok["parity_ok"])
            self.assertEqual(res_ok["max_pad_delta_um"], 0.0)

            # Simulate a 5 mm C++ pad-transform regression -> must fail parity!
            bad_cpp = json.loads(json.dumps(good_cpp))
            bad_cpp["pads"][0]["x_um"] += 5000.0

            def fake_cpp_bad(cmd, timeout=120.0, env=None):
                with open(env["KR_DUMP_PCB_OUT"], "w", encoding="utf-8") as fout:
                    json.dump(bad_cpp, fout)
                return mock.Mock(returncode=0, stdout="", stderr="")

            with mock.patch.object(nrc, "_run_cmd", side_effect=fake_cpp_bad):
                res_bad = nrc.cross_check_cpp_parser("fake_kr_tests", pcb_path, native, d, "syn10")
            self.assertFalse(res_bad["parity_ok"])
            self.assertGreater(res_bad["max_pad_delta_um"], 4999.0)

    def test_cli_deterministic_path_free_json_and_mocked_drc(self):
        with tempfile.TemporaryDirectory() as d:
            pcb_path = os.path.join(d, "syn10.kicad_pcb")
            dsn_path = os.path.join(d, "syn10.dsn")
            json1 = os.path.join(d, "rep1.json")
            json2 = os.path.join(d, "rep2.json")
            md_path = os.path.join(d, "rep.md")
            with open(pcb_path, "w", encoding="utf-8", newline="") as f:
                f.write(_make_kicad10_pcb())
            with open(dsn_path, "w", encoding="utf-8", newline="") as f:
                f.write(_make_kicad10_dsn())

            rc1 = nrc.main(["--pcb", pcb_path, "--dsn", dsn_path, "--json", json1, "--markdown", md_path, "--strict"])
            rc2 = nrc.main(["--pcb", pcb_path, "--dsn-dir", d, "--json", json2, "--strict"])
            self.assertEqual(rc1, 0)
            self.assertEqual(rc2, 0)
            with open(json1, encoding="utf-8") as f1, open(json2, encoding="utf-8") as f2:
                txt1, txt2 = f1.read(), f2.read()
            self.assertEqual(txt1, txt2)
            rep = json.loads(txt1)
            self.assertEqual(rep["schema_version"], 1)
            self.assertEqual(rep["summary"]["boards_ok"], 1)
            self.assertNotIn(d, txt1)
            self.assertNotIn(d.replace("\\", "/"), txt1)
            self.assertIsNone(re.search(r'"[A-Za-z]:[/\\]', txt1))

            with open(md_path, encoding="utf-8") as fm:
                md_txt = fm.read()
            self.assertIn("`syn10`", md_txt)
            self.assertIn("overlap_pads:2", md_txt)
            self.assertIn("fp_cu_gfx:3", md_txt)

            buf_err = io.StringIO()
            with contextlib.redirect_stderr(buf_err):
                self.assertEqual(nrc.main([]), 2)
                self.assertEqual(nrc.main(["--pcb", pcb_path, "--drc", "--kicad-cli", os.path.join(d, "missing")]), 2)
                self.assertEqual(nrc.main(["--pcb", pcb_path, "--export-dsn", "--kicad-python", os.path.join(d, "missing")]), 2)

            sample_drc = {
                "violations": [
                    {"type": "clearance", "severity": "error"},
                    {"type": "silk_overlap", "severity": "warning"},
                ],
                "unconnected_items": [{"type": "unconnected_items"}],
            }

            def fake_run_cmd(cmd, timeout=180.0, env=None):
                out_idx = cmd.index("--output") + 1
                with open(cmd[out_idx], "w", encoding="utf-8") as fout:
                    json.dump(sample_drc, fout)
                return mock.Mock(returncode=0, stdout="", stderr="")

            with mock.patch.object(nrc, "_run_cmd", side_effect=fake_run_cmd):
                res = nrc.check_drc_parity("fake-cli", pcb_path, _make_kicad10_pcb(), d, "syn10")
            self.assertTrue(res["parity_ok"])
            self.assertEqual(res["original"]["errors"], 1)
            self.assertEqual(res["original"]["warnings"], 1)
            self.assertEqual(res["original"]["unconnected_count"], 1)

            bad_drc = {"violations": [], "unconnected_items": []}
            calls = [sample_drc, bad_drc]

            def fake_mismatch_cmd(cmd, timeout=180.0, env=None):
                out_idx = cmd.index("--output") + 1
                with open(cmd[out_idx], "w", encoding="utf-8") as fout:
                    json.dump(calls.pop(0), fout)
                return mock.Mock(returncode=0, stdout="", stderr="")

            with mock.patch.object(nrc, "_run_cmd", side_effect=fake_mismatch_cmd), \
                 mock.patch.object(nrc, "find_kicad_cli", return_value="fake-cli"):
                buf_out = io.StringIO()
                with contextlib.redirect_stdout(buf_out):
                    rc_fail = nrc.main(["--pcb", pcb_path, "--drc", "--strict", "--print-table"])
            self.assertEqual(rc_fail, 1)
            self.assertIn("FAIL", buf_out.getvalue())


class LiveCorpusAndKiCadTests(unittest.TestCase):
    def test_all_21_krt_corpus_boards_lossless_and_structural_features(self):
        krt_boards = nrc.discover_krt_boards()
        if len(krt_boards) != 21:
            if REQUIRE_LIVE:
                self.fail(f"KR_REQUIRE_LIVE=1 but expected 21 KRT corpus boards, found {len(krt_boards)}")
            self.skipTest(f"expected 21 KRT corpus boards, found {len(krt_boards)}")

        kr_exe = KR_TESTS_EXE if (KR_TESTS_EXE and os.path.isfile(KR_TESTS_EXE)) else None
        rows = [nrc.check_board(p, suite="krt", kr_tests_exe=kr_exe) for p in krt_boards]
        rep = nrc.build_report(rows)
        self.assertEqual(rep["schema_version"], 1)
        self.assertEqual(rep["summary"]["boards_total"], 21)
        self.assertEqual(rep["summary"]["boards_ok"], 21)
        self.assertEqual(rep["summary"]["zero_edit_byte_identical"], 21)
        self.assertEqual(rep["summary"]["add_remove_byte_identical"], 21)
        self.assertEqual(rep["summary"]["silkscreen_preserved"], 21)
        if kr_exe:
            self.assertEqual(rep["summary"]["cpp_checked"], 21)
            self.assertEqual(rep["summary"]["cpp_parity_ok"], 21)
        self.assertEqual(rep["summary"]["schema_versions"], {"20211014": 1, "20241229": 3, "20260206": 17})

        by_name = {r["board"]: r for r in rep["boards"]}
        self.assertTrue(by_name["ulx3s"]["roundtrip"]["silkscreen_preserved"])
        self.assertGreaterEqual(by_name["ulx3s"]["roundtrip"]["top_silkscreen_items"], 600)
        glasgow_pairs = {
            (o["pad_a"], o["pad_b"], o["coincident"])
            for o in by_name["glasgow_revC"]["structural_features"]["overlapping_same_net_pads"]
        }
        self.assertIn(("J1-A4", "J1-B9", True), glasgow_pairs)
        self.assertIn(("J1-A9", "J1-B4", True), glasgow_pairs)
        esp_gfx = {
            (g["ref"], g["pad"])
            for g in by_name["esp_prog"]["structural_features"]["footprint_copper_graphic_overlaps"]
        }
        self.assertIn(("U2", "2"), esp_gfx)
        watchy_gfx = {
            (g["ref"], g["pad"])
            for g in by_name["watchy"]["structural_features"]["footprint_copper_graphic_overlaps"]
        }
        self.assertIn(("AE1", "1"), watchy_gfx)
        self.assertIn(("AE1", "2"), watchy_gfx)

    def test_live_29_boards_kicad_drc_and_dsn_parity(self):
        kcli = nrc.find_kicad_cli()
        kpy = nrc.find_kicad_python()
        demos = nrc.discover_demo_boards()
        krt = nrc.discover_krt_boards()
        missing = []
        if not kcli:
            missing.append("kicad-cli")
        if not kpy:
            missing.append("KiCad Python (pcbnew)")
        if len(demos) != 8:
            missing.append(f"8 KiCad demos (found {len(demos)})")
        if len(krt) != 21:
            missing.append(f"21 KRT corpus boards (found {len(krt)})")
        if missing:
            msg = "live 29-board prerequisites missing: " + ", ".join(missing)
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but " + msg)
            self.skipTest(msg)

        kr_exe = KR_TESTS_EXE if (KR_TESTS_EXE and os.path.isfile(KR_TESTS_EXE)) else None
        with tempfile.TemporaryDirectory(prefix="hr_29board_live_") as d:
            rows = []
            for p in demos:
                rows.append(nrc.check_board(
                    p, suite="demos", export_dsn_python=kpy, kicad_cli=kcli,
                    run_drc=True, kr_tests_exe=kr_exe, workdir=d,
                ))
            for p in krt:
                rows.append(nrc.check_board(
                    p, suite="krt", export_dsn_python=kpy, kicad_cli=kcli,
                    run_drc=True, kr_tests_exe=kr_exe, workdir=d,
                ))
            rep = nrc.build_report(rows)
            s = rep["summary"]
            self.assertEqual(s["boards_total"], 29)
            self.assertEqual(s["boards_ok"], 29)
            self.assertEqual(s["zero_edit_byte_identical"], 29)
            self.assertEqual(s["add_remove_byte_identical"], 29)
            self.assertEqual(s["silkscreen_preserved"], 29)
            self.assertEqual(s["drc_checked"], 29)
            self.assertEqual(s["drc_parity_ok"], 29)
            self.assertEqual(s["dsn_compared"], 29)
            self.assertEqual(s["dsn_pad_net_parity_ok"], 29)
            if kr_exe:
                self.assertEqual(s["cpp_checked"], 29)
                self.assertEqual(s["cpp_parity_ok"], 29)


if __name__ == "__main__":
    unittest.main()
