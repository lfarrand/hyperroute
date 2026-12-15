#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and live 29-board tests for tools/native_roundtrip_check.py (Plan Item 65, PR 3).

Covers:
  - Zero-SWIG guarantee (AST check that tools/native_roundtrip_check.py never imports pcbnew).
  - Offline synthetic KiCad 6 (20211014), KiCad 8 (20241229), and KiCad 10 (20260206)
    `.kicad_pcb` + `.kicad_pro` + `.kicad_dru` + `.dsn` round-trip and parity checks:
      * overlapping same-net USB-C pads (glasgow_revC J1 A4/B9 & A9/B4 pattern),
      * duplicate pad numbers vs DSN `@N` mangling,
      * footprint `<no net>` copper-graphic overlaps (esp_prog U2-2 / watchy AE1-1, AE1-2 pattern),
      * `(locked yes)` vs bare `locked`, `(group ...)`, `(die_length ...)`, `(keepout ...)`,
      * `F.SilkS`/`B.SilkS` hash preservation across zero-edit and synthetic add+remove edits,
      * JSON report determinism (`schema_version == 1`) and zero local-path leaks,
      * error paths, CLI exit codes, mocked DRC parity & mismatch detection.
  - Live 29-board corpus + KiCad 10.0.8 check (skipped cleanly when KiCad/demos absent).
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


def _make_kicad6_dsn():
    return (
        '(pcb "syn6.dsn"\n'
        '  (parser (string_quote "))\n'
        '  (resolution mm 1000)\n'
        '  (structure\n'
        '    (layer F.Cu (type signal))\n'
        '    (layer B.Cu (type signal))\n'
        '    (rule (width 200) (clearance 150))\n'
        '  )\n'
        '  (placement\n'
        '    (component "Lib:U" (place U1 10000 -20000 front 90))\n'
        '    (component "Lib:J" (place J1 30000 -20000 front 180))\n'
        '  )\n'
        '  (network\n'
        '    (net "SIG_A" (pins U1-1 J1-1))\n'
        '    (net "GND" (pins U1-2 J1-2))\n'
        '    (class kicad_default "SIG_A" "GND" (rule (width 200) (clearance 150)))\n'
        '  )\n'
        '  (wiring\n'
        '    (wire (path F.Cu 200 10000 -19000 30000 -20000) (net "SIG_A"))\n'
        '    (via "Via[0-1]_600:300_um" 20000 -20000 (net "SIG_A"))\n'
        '  )\n'
        ')\n'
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
        '\t\t(fp_circle (center 2 0) (end 2.3 0) (layer "F.Cu"))\n'
        '\t\t(fp_rect (start -0.2 -0.2) (end 0.2 0.2) (layer "F.Cu"))\n'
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
        '  (structure\n'
        '    (layer top_copper (type signal))\n'
        '    (layer bottom_copper (type signal))\n'
        '    (rule (width 2000) (clearance 1500))\n'
        '  )\n'
        '  (placement\n'
        '    (component "USB:TypeC" (place "J-1" 100000 -100000 front 0))\n'
        '    (component "IC:QFN_Dup" (place U1 250000 -100000 front 0))\n'
        '    (component "Reg:SOT" (place U2 400000 -100000 front 0))\n'
        '    (component "Ant:Meander" (place AE1 550000 -100000 front 0))\n'
        '    (component "TP:TestPoint" (place TP4 600000 -100000 front 0) (place TP4_1 620000 -100000 front 0))\n'
        '  )\n'
        '  (network\n'
        '    (net "/xVBUS" (pins "J-1"-"A4" "J-1"-B9 J-1-"A9" J-1-B4))\n'
        '    (net "GND" (pins U1-57 U1-57@1 AE1-2 TP4-1 TP4_1-1))\n'
        '    (net "SIG\'\'Q" (pins U1-1 U2-2))\n'
        '    (net "ANT_FEED" (pins AE1-1))\n'
        '    (net @:no_net_0)\n'
        '    (class kicad_default "/xVBUS" "GND" (rule (width 2000) (clearance 1500)))\n'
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
        pro = json.dumps({
            "board": {"design_settings": {"rules": {"min_track_width": 0.15, "min_clearance": 0.12}}},
            "net_settings": {"classes": [{"name": "Default", "track_width": 0.2, "clearance": 0.15}]},
        })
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
        self.assertTrue(cmp_res["copper_layer_parity_ok"])
        self.assertTrue(cmp_res["net_parity_ok"])
        self.assertTrue(cmp_res["pad_parity_ok"])
        self.assertEqual(cmp_res["existing_copper"]["wiring_mode"], "full_board_dsn")
        self.assertEqual(cmp_res["existing_copper"]["dsn_wire_segments"], 1)
        self.assertEqual(cmp_res["existing_copper"]["dsn_vias"], 1)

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

        # Overlapping same-net USB-C pads (glasgow_revC J1 A4/B9 and A9/B4 pattern)
        overlaps = native["structural_features"]["overlapping_same_net_pads"]
        pairs = {(o["pad_a"], o["pad_b"], o["coincident"]) for o in overlaps}
        self.assertIn(("J-1-A4", "J-1-B9", True), pairs)
        self.assertIn(("J-1-A9", "J-1-B4", True), pairs)

        # Duplicate pad number (U1 pad 57 x2)
        dups = native["structural_features"]["duplicate_pad_numbers"]
        self.assertEqual(dups, [{"ref": "U1", "pad_number": "57", "count": 2}])

        # Footprint copper-graphic overlaps (esp_prog U2-2 & watchy AE1-1/AE1-2 pattern)
        gfx_ov = {(g["ref"], g["pad"], g["layer"]) for g in native["structural_features"]["footprint_copper_graphic_overlaps"]}
        self.assertIn(("U2", "2", "F.Cu"), gfx_ov)
        self.assertIn(("AE1", "1", "F.Cu"), gfx_ov)
        self.assertIn(("AE1", "2", "F.Cu"), gfx_ov)

        # Silkscreen hash covers footprint-level F.SilkS logotype (EMARD fp_poly + properties)
        rt, restored = nrc.verify_lossless_roundtrip(raw, native)
        self.assertTrue(rt["zero_edit_byte_identical"])
        self.assertTrue(rt["add_remove_byte_identical"])
        self.assertTrue(rt["silkscreen_preserved"])
        self.assertGreaterEqual(rt["top_silkscreen_items"], 6)
        self.assertEqual(restored, raw)

        # Native vs DSN parity accounts for @N mangling, quote escaping, and stripped wiring
        dsn = nrc.extract_dsn_summary(_make_kicad10_dsn())
        cmp_res = nrc.compare_native_vs_dsn(native, dsn)
        self.assertTrue(cmp_res["copper_layer_parity_ok"])
        self.assertTrue(cmp_res["net_parity_ok"])
        self.assertTrue(cmp_res["pad_parity_ok"])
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
        self.assertAlmostEqual(nrc._dsn_scale_to_um("mil", 10.0), 2.54)
        self.assertAlmostEqual(nrc._dsn_scale_to_um("inch", 100.0), 254.0)
        self.assertAlmostEqual(nrc._dsn_scale_to_um("unknown", 10.0), 0.1)

        native = nrc.extract_native_board(_make_kicad6_pcb(), board_name="syn6")
        bad_dsn = nrc.extract_dsn_summary(
            '(pcb "bad.dsn" (parser (string_quote ")) (resolution um 1)\n'
            '  (structure (layer F.Cu (type signal)) (layer B.Cu (type signal)))\n'
            '  (placement (component "C" (place U1 0 0 front 0) (place J1 0 0 front 0)))\n'
            '  (network (net "SIG_A" (pins U1-1 U1-99)) (net "EXTRA_NET" (pins J1-2)))\n'
            ')\n'
        )
        cmp_res = nrc.compare_native_vs_dsn(native, bad_dsn)
        self.assertFalse(cmp_res["net_parity_ok"])
        self.assertEqual(cmp_res["only_native_nets"], ["GND"])
        self.assertEqual(cmp_res["only_dsn_nets"], ["EXTRA_NET"])
        self.assertFalse(cmp_res["pad_parity_ok"])
        self.assertEqual(len(cmp_res["pad_mismatches"]), 1)
        self.assertEqual(cmp_res["pad_mismatches"][0]["only_native"], ["J1-1"])
        self.assertEqual(cmp_res["pad_mismatches"][0]["only_dsn"], ["U1-99"])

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
            # Zero local path leaks (no temp directory path, no drive letter, no backslash paths)
            self.assertNotIn(d, txt1)
            self.assertNotIn(d.replace("\\", "/"), txt1)
            self.assertIsNone(re.search(r'"[A-Za-z]:[/\\]', txt1))

            with open(md_path, encoding="utf-8") as fm:
                md_txt = fm.read()
            self.assertIn("`syn10`", md_txt)
            self.assertIn("overlap_pads:2", md_txt)
            self.assertIn("fp_cu_gfx:3", md_txt)

            # CLI error exits
            buf_err = io.StringIO()
            with contextlib.redirect_stderr(buf_err):
                self.assertEqual(nrc.main([]), 2)
                self.assertEqual(nrc.main(["--pcb", pcb_path, "--drc", "--kicad-cli", os.path.join(d, "missing")]), 2)
                self.assertEqual(nrc.main(["--pcb", pcb_path, "--export-dsn", "--kicad-python", os.path.join(d, "missing")]), 2)

            # Mocked DRC parity (matching and mismatching)
            sample_drc = {
                "violations": [
                    {"type": "clearance", "severity": "error"},
                    {"type": "silk_overlap", "severity": "warning"},
                ],
                "unconnected_items": [{"type": "unconnected_items"}],
            }

            def fake_run_cmd(cmd, timeout=180.0):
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

            # Strict failure when DRC mismatches
            bad_drc = {"violations": [], "unconnected_items": []}
            calls = [sample_drc, bad_drc]

            def fake_mismatch_cmd(cmd, timeout=180.0):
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
            self.skipTest(f"expected 21 KRT corpus boards, found {len(krt_boards)}")

        rows = [nrc.check_board(p, suite="krt") for p in krt_boards]
        rep = nrc.build_report(rows)
        self.assertEqual(rep["schema_version"], 1)
        self.assertEqual(rep["summary"]["boards_total"], 21)
        self.assertEqual(rep["summary"]["boards_ok"], 21)
        self.assertEqual(rep["summary"]["zero_edit_byte_identical"], 21)
        self.assertEqual(rep["summary"]["add_remove_byte_identical"], 21)
        self.assertEqual(rep["summary"]["silkscreen_preserved"], 21)
        self.assertEqual(rep["summary"]["schema_versions"], {"20211014": 1, "20241229": 3, "20260206": 17})

        by_name = {r["board"]: r for r in rep["boards"]}
        # ulx3s licence-protected top-silkscreen logotypes preserved verbatim
        self.assertTrue(by_name["ulx3s"]["roundtrip"]["silkscreen_preserved"])
        self.assertGreaterEqual(by_name["ulx3s"]["roundtrip"]["top_silkscreen_items"], 600)
        # glasgow_revC overlapping J1 A4/B9 and A9/B4 USB-C pads detected
        glasgow_pairs = {
            (o["pad_a"], o["pad_b"], o["coincident"])
            for o in by_name["glasgow_revC"]["structural_features"]["overlapping_same_net_pads"]
        }
        self.assertIn(("J1-A4", "J1-B9", True), glasgow_pairs)
        self.assertIn(("J1-A9", "J1-B4", True), glasgow_pairs)
        # esp_prog U2-2 and watchy AE1-1/AE1-2 footprint copper-graphic overlaps detected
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
        demos = nrc.discover_demo_boards()
        krt = nrc.discover_krt_boards()
        if not kcli or len(demos) != 8 or len(krt) != 21:
            self.skipTest("KiCad CLI and all 29 benchmark boards (8 demos + 21 KRT) are required")
        kpy = nrc.find_kicad_python()

        with tempfile.TemporaryDirectory(prefix="hr_29board_live_") as d:
            rows = []
            for p in demos:
                rows.append(nrc.check_board(p, suite="demos", export_dsn_python=kpy, kicad_cli=kcli, run_drc=True, workdir=d))
            for p in krt:
                rows.append(nrc.check_board(p, suite="krt", export_dsn_python=kpy, kicad_cli=kcli, run_drc=True, workdir=d))
            rep = nrc.build_report(rows)
            s = rep["summary"]
            self.assertEqual(s["boards_total"], 29)
            self.assertEqual(s["boards_ok"], 29)
            self.assertEqual(s["zero_edit_byte_identical"], 29)
            self.assertEqual(s["add_remove_byte_identical"], 29)
            self.assertEqual(s["silkscreen_preserved"], 29)
            self.assertEqual(s["drc_checked"], 29)
            self.assertEqual(s["drc_parity_ok"], 29)
            if kpy:
                self.assertEqual(s["dsn_compared"], 29)
                self.assertEqual(s["dsn_pad_net_parity_ok"], 29)


if __name__ == "__main__":
    unittest.main()
