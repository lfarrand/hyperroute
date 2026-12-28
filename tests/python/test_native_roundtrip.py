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
        '    (image "Lib:U" (pin "P_U1_1" 1 1000 0) (pin "P_U1_2" 2 -1000 0))\n'
        '    (image "Lib:J" (pin "P_J1_1" (rotate 90) 1 0 0) (pin "P_J1_2" (rotate 225) 2 2000 0))\n'
        '    (padstack "P_U1_1" (shape (path F.Cu 1000 -300 0 300 0)) (shape (path B.Cu 1000 -300 0 300 0)))\n'
        '    (padstack "P_U1_2" (shape (circle F.Cu 800)) (shape (circle B.Cu 800)))\n'
        '    (padstack "P_J1_1" (shape (rect F.Cu -500 -300 500 300)))\n'
        '    (padstack "P_J1_2" (shape (rect F.Cu -500 -300 500 300)))\n'
        '    (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)))\n'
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
        '      (pin "P_USBC" A4 -2445 4045) (pin "P_USBC" B9 -2445 4045)\n'
        '      (pin "P_USBC" A9 2445 4045) (pin "P_USBC" B4 2445 4045)\n'
        '    )\n'
        '    (image "IC:QFN_Dup" (pin "P_500" 57 -1000 0) (pin "P_500" 57@1 1000 0) (pin "P_500" 1 0 -2000))\n'
        '    (image "Reg:SOT" (pin "P_1000" 2 0 0))\n'
        '    (image "Ant:Meander" (pin "P_500" 1 0 0) (pin "P_500" 2 2000 0))\n'
        '    (image "TP:TestPoint" (pin "P_CIR800" 1 0 0))\n'
        '    (padstack "P_USBC" (shape (polygon top_copper 0 -725 -148 -682 -252 -578 -295 578 -295 682 -252 725 -148 725 148 682 252 578 295 -578 295 -682 252 -725 148)))\n'
        '    (padstack "P_500" (shape (rect top_copper -250 -250 250 250)))\n'
        '    (padstack "P_1000" (shape (rect top_copper -500 -500 500 500)))\n'
        '    (padstack "P_CIR800" (shape (circle top_copper 800)))\n'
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


class IpcPadTests(unittest.TestCase):
    def test_fixed_columns_signed_axes_and_holes(self):
        # A back pad, a plated slot, an unnumbered hole and a via.
        text = (
            "P  UNITS CUST 0\n"
            "327GND              C2    -1          A02X+006898Y-006693X0220Y0244R090 S1\n"
            "317GND              J1    -2    D0394PA00X-003937Y+006906X0669Y1300R270 S0\n"
            "367N/C              USB1       MD0236UA00X+002126Y+001378X0236Y0000R090 S0\n"
            "317GND              VIA        MD0059PA00X+049109Y-026706X0098Y0000R000 S3\n"
            "999\n"
        )
        self.assertEqual(nrc.parse_ipcd356(text), [
            nrc.IpcPad("C2", "1", 6898 * 2540, 6693 * 2540),
            nrc.IpcPad("J1", "2", -3937 * 2540, -6906 * 2540),
            nrc.IpcPad("USB1", "", 2126 * 2540, -1378 * 2540),
        ])
        for bad in (text.replace("CUST 0", "CUST 1"), text[:-4], text.replace("X+", "X ")):
            with self.assertRaises(ValueError):
                nrc.parse_ipcd356(bad)

    @staticmethod
    def samples(points, technical=False):
        for origin in range(0, 2540, 635):
            def tick(value):
                return round((value - origin) / 2540) * 2540

            yield origin, origin, technical, [
                nrc.IpcPad(ref, pin, tick(x), tick(y)) for ref, pin, x, y in points
            ]

    def test_precision_and_first_difference(self):
        # The nearest single 0.1 mil tick is over 1 um from this centre.
        points = [("C1", "1", 1269, -1269), ("C2", "2", 0, 0)]
        pads = [dict(ref=r, pad=i, x_um=x / 1000, y_um=y / 1000, copper_layers=["B.Cu"])
                for r, i, x, y in points]
        single = nrc.compare_ipc_pads(pads, list(self.samples(points))[:1])
        self.assertFalse(single["parity_ok"])
        result = nrc.compare_ipc_pads(pads, self.samples(points))
        self.assertTrue(result["parity_ok"])
        self.assertLessEqual(result["max_bound_nm"], 899)
        pads[0]["x_um"] += 1.001
        pads[1]["x_um"] += 5
        bad = nrc.compare_ipc_pads(pads, self.samples(points))
        self.assertFalse(bad["parity_ok"])
        self.assertIn("C1-1", bad["first_mismatch"])

    def test_duplicate_pins_reordered_missing_extra_and_inconsistent(self):
        points = [("USB1", "", 0, 0), ("USB1", "", 500000, 0)]
        pads = [dict(ref="USB1", pad="", x_um=x, y_um=0, copper_layers=["F.Cu"]) for x in (500, 0)]
        self.assertEqual(nrc.compare_ipc_pads(pads, self.samples(points))["pads_checked"], 2)
        for group, message in ((points[:1], "missing"), (points + points, "extra")):
            result = nrc.compare_ipc_pads(pads, self.samples(group))
            self.assertIn(message, result["first_mismatch"])
        mixed = list(self.samples(points))
        mixed[-1] = next(self.samples([("USB1", "", 90000, 0)] + points[1:]))
        self.assertFalse(nrc.compare_ipc_pads(pads, mixed)["parity_ok"])

    def test_duplicate_pins_cannot_mix_axes_between_exports(self):
        actual = [("J1", "", 100, 1410), ("J1", "", 1200, 2510)]
        # Swap Y positions. Both pads move 1,100 nm from the nearest true
        # position, but the four unordered sets of IPC records stay the same.
        swapped = [("J1", "", 100, 2510), ("J1", "", 1200, 1410)]
        for original, wrong in zip(self.samples(actual), self.samples(swapped)):
            self.assertCountEqual(original[3], wrong[3])
        pads = [dict(ref=r, pad=i, x_um=x / 1000, y_um=y / 1000, copper_layers=["F.Cu"])
                for r, i, x, y in swapped]
        result = nrc.compare_ipc_pads(pads, self.samples(actual))
        self.assertFalse(result["parity_ok"])
        self.assertIn("J1-: ambiguous", result["first_mismatch"])
        same = nrc.compare_ipc_pads([pads[0], pads[0]], self.samples([swapped[0]] * 2))
        self.assertTrue(same["parity_ok"])
        self.assertEqual(same["pads_checked"], 2)

    def test_bound_includes_cpp_dump_rounding(self):
        # The farthest corner is (0, 0). The dump rounds to whole nm.
        # (635, 772) is within 1 um, but (635.49, 772.49) is outside.
        pad = dict(ref="J1", pad="2", x_um=0.635, y_um=0.772, copper_layers=["F.Cu"])
        result = nrc.compare_ipc_pads([pad], self.samples([("J1", "2", 1, 1)]))
        self.assertFalse(result["parity_ok"])
        self.assertIn("J1-2", result["first_mismatch"])

    def test_rotated_back_and_slotted_pad_coordinates(self):
        raw = (_make_kicad6_pcb().replace('(drill 0.6)', '(drill oval 0.6 0.9)')
               .replace('(layer "F.Cu") (at 30 20 180)', '(layer "B.Cu") (at 30 20 180)')
               .replace('(layers "F.Cu")', '(layers "B.Cu")'))
        native = nrc.extract_native_board(raw, board_name="slot")
        pads = [dict(ref=p["ref"], pad=p["pad_number"], x_um=p["x_um"], y_um=p["y_um"],
                     copper_layers=p["copper_layers"]) for p in native["_pads"]]
        self.assertEqual(pads[-1]["copper_layers"], ["B.Cu"])
        points = [("U1", "1", 10000000, 19000000), ("U1", "2", 10000000, 21000000),
                  ("U1", "", 12000000, 20000000), ("J1", "1", 30000000, 20000000),
                  ("J1", "2", 28000000, 20000000)]
        self.assertTrue(nrc.compare_ipc_pads(pads, self.samples(points))["parity_ok"])

    def test_supplemental_export_preserves_original_and_origin(self):
        raw = ('(kicad_pcb (setup (aux_axis_origin -1 2)) '
               '(footprint "A" (pad "" smd rect (layers "B.Paste"))))')
        original = nrc.IpcPad("U1", "1", 0, 0)
        extra = nrc.IpcPad("U1", "", 2540, 2540)

        def export(cli, path, directory):
            if path == "board":
                return [original]
            with open(path, encoding="utf-8") as f:
                text = f.read()
            self.assertIn('"B.Paste"', text)
            return [extra, original] if '"F.Cu"' in text else [original]

        with tempfile.TemporaryDirectory() as d:
            root = nrc.parse_kicad_sexpr(raw)
            with mock.patch.object(nrc, "_ipc_export", side_effect=export):
                rows = [(x, y, flag, list(rs)) for x, y, flag, rs in
                        nrc._ipc_samples("cli", "board", raw, root, d)]
            self.assertEqual(len(rows), 8)
            self.assertEqual(rows[0], (-1000000, 2000000, False, [original]))
            self.assertEqual(rows[-1], (-998095, 2001905, True, [extra]))
            with mock.patch.object(nrc, "_ipc_export", side_effect=[[original], [extra]]):
                with self.assertRaisesRegex(ValueError, "U1-1"):
                    list(nrc._ipc_samples("cli", "board", raw, root, d))
            with mock.patch.object(nrc, "_ipc_export", return_value=[]):
                empty = "(kicad_pcb (setup))"
                self.assertEqual(len(list(nrc._ipc_samples(
                    "cli", "board", empty, nrc.parse_kicad_sexpr(empty), d))), 4)

    def test_cli_compares_cpp_dump_and_reports_bad_pad(self):
        raw = _make_kicad6_pcb()
        native = nrc.extract_native_board(raw, board_name="slot")
        pads = [dict(ref=p["ref"], pad=p["pad_number"], x_um=p["x_um"], y_um=p["y_um"],
                     net=p["net_name"], locked=p["locked"], copper_layers=p["copper_layers"])
                for p in native["_pads"]]
        points = [(p["ref"], p["pad"], p["x_um"] * 1000, p["y_um"] * 1000) for p in pads]
        cpp = dict(format_version=native["format_version"], uses_named_nets=False,
                   copper_layers=native["copper_layers"], zero_edit_byte_identical=True,
                   add_remove_byte_identical=True, counts=dict(native["counts"], zones=0), pads=pads)

        def dump(cmd, env, timeout):
            with open(env["KR_DUMP_PCB_OUT"], "w", encoding="utf-8") as f:
                json.dump(cpp, f)
            return mock.Mock(returncode=0)

        with tempfile.TemporaryDirectory() as d:
            pcb = os.path.join(d, "slot.kicad_pcb")
            report = os.path.join(d, "result.json")
            with open(pcb, "w", encoding="utf-8") as f:
                f.write(raw)
            args = ["--pcb", pcb, "--ipcd356", "--kr-tests", sys.executable,
                    "--kicad-cli", sys.executable, "--json", report, "--strict"]
            for offset, expected in ((0, 0), (2, 1)):
                pads[0]["x_um"] += offset
                with mock.patch.object(nrc, "_run_cmd", side_effect=dump), \
                        mock.patch.object(nrc, "_ipc_samples", return_value=self.samples(points)), \
                        mock.patch("sys.stderr") as errors:
                    self.assertEqual(nrc.main(args), expected)
                with open(report, encoding="utf-8") as f:
                    ipc = json.load(f)["boards"][0]["cpp_crosscheck"]["ipcd356"]
                self.assertEqual(ipc["parity_ok"], expected == 0)
                if expected:
                    self.assertIn("slot: U1-1", str(errors.write.call_args_list))
                    self.assertIn("U1-1", ipc["first_mismatch"])

    def test_cli_requires_cpp_and_rejects_stale_export(self):
        with tempfile.TemporaryDirectory() as d:
            pcb = os.path.join(d, "board.kicad_pcb")
            with open(pcb, "w", encoding="utf-8") as f:
                f.write(_make_kicad6_pcb())
            self.assertEqual(nrc.main(["--pcb", pcb, "--ipcd356"]), 2)
            with open(os.path.join(d, "pads.d356"), "w", encoding="utf-8") as f:
                f.write("P  UNITS CUST 0\n999\n")
            with mock.patch.object(nrc, "_run_cmd", return_value=mock.Mock(returncode=0)):
                with self.assertRaises(RuntimeError):
                    nrc._ipc_export("cli", pcb, d)

            def export(cmd):
                with open(cmd[cmd.index("-o") + 1], "w", encoding="utf-8") as f:
                    f.write("P  UNITS CUST 0\n999\n")
                return mock.Mock(returncode=0)

            with mock.patch.object(nrc, "_run_cmd", side_effect=export):
                self.assertEqual(nrc._ipc_export("cli", pcb, d), [])
            with self.assertRaisesRegex(ValueError, "requires kr_tests"):
                nrc.check_board(pcb, ipcd356=True)
            with self.assertRaisesRegex(ValueError, "Missing KiCad setup"):
                list(nrc._ipc_samples("cli", pcb, "", nrc.parse_kicad_sexpr("(kicad_pcb)"), d))

    def test_supplemental_record_cannot_replace_original(self):
        pads = [dict(ref="U1", pad="", x_um=0, y_um=0, copper_layers=layers)
                for layers in ([], ["F.Cu"])]
        points = [("U1", "", 0, 0)]
        samples = list(self.samples(points)) + list(self.samples(points, technical=True))
        result = nrc.compare_ipc_pads(pads, samples)
        self.assertTrue(result["parity_ok"])
        self.assertEqual(result["supplemental_pads"], 1)
        self.assertEqual(result["pads_checked"], 2)
        self.assertFalse(nrc.compare_ipc_pads(pads, self.samples(points * 2))["parity_ok"])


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
        native = nrc.extract_native_board(raw, board_name="syn6", pro_text=pro)
        self.assertEqual(native["format_version"], 20211014)
        self.assertFalse(native["uses_named_nets"])
        self.assertEqual(native["copper_layers"], ["F.Cu", "B.Cu"])
        self.assertEqual(native["user_layers"], ["Dwgs.User"])
        self.assertEqual(native["counts"]["locked_bare"], 4)
        self.assertEqual(native["counts"]["arcs"], 1)
        self.assertEqual(native["counts"]["vias"], 1)
        self.assertTrue(native["rules"]["project"]["has_project"])
        self.assertFalse(native["rules"]["dru"]["has_dru"])

        rt, restored = nrc.verify_lossless_roundtrip(raw, native)
        self.assertTrue(rt["zero_edit_byte_identical"])
        self.assertTrue(rt["synthetic_segment_parsed"])
        self.assertTrue(rt["add_remove_byte_identical"])
        self.assertTrue(rt["silkscreen_preserved"])
        self.assertEqual(restored, raw)

        dsn = nrc.extract_dsn_summary(_make_kicad6_dsn())
        cmp_res = nrc.compare_native_vs_dsn(native, dsn)
        self.assertTrue(cmp_res["overall_ok"], cmp_res)
        self.assertTrue(cmp_res["copper_layer_parity_ok"])
        self.assertTrue(cmp_res["net_parity_ok"])
        self.assertTrue(cmp_res["pad_parity_ok"])
        self.assertTrue(cmp_res["pad_position_parity_checked"])
        self.assertTrue(cmp_res["pad_position_parity_ok"])
        self.assertTrue(cmp_res["pad_geometry_parity_checked"])
        self.assertTrue(cmp_res["pad_geometry_parity_ok"])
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
                ("no_images", _make_kicad6_dsn().replace("(image ", "(omitted "), "incomplete"),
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
                        rc = nrc.main(["--pcb", pcb_path, "--dsn", dsn_path, "--strict", "--print-table"])
                    self.assertEqual(rc, 1)
                    if which == "incomplete":
                        self.assertIn("INCOMPLETE", buf.getvalue())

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
        for bad_dsn in ("", "bare", "(pcb", "(pcb))", '(pcb "unterm)', '(pcb "a") (pcb "b")', '(pcb "a") trailing'):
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
            # KiCad can cut a list of 499 short, so it gives no count. The parity check then counts the boards.
            self.assertIsNone(nrc.summarize_drc_json({"unconnected_items": [{}] * 499})["unconnected_count"])
            cut_drc = dict(sample_drc, unconnected_items=[{}] * 499)

            def fake_cut_cmd(cmd, timeout=180.0, env=None):
                with open(cmd[cmd.index("--output") + 1], "w", encoding="utf-8") as fout:
                    json.dump(cut_drc, fout)
                return mock.Mock(returncode=0, stdout="", stderr="")

            def spread(pads):
                return "(kicad_pcb (version 20241229) (generator pcbnew) (layers (0 F.Cu signal) (2 B.Cu signal)) (net 0 \"\") " \
                    "(net 1 N) (footprint F (layer F.Cu) (uuid u) (at 0 0) (property Reference U1)" + "".join(
                        f" (pad {i} smd rect (at {i} 0) (size 0.5 0.5) (layers F.Cu) (net 1 N))" for i in range(pads)) + "))"

            spread_path = os.path.join(d, "spread.kicad_pcb")
            with open(spread_path, "w", encoding="utf-8") as f:
                f.write(spread(601))
            with mock.patch.object(nrc, "_run_cmd", side_effect=fake_cut_cmd):
                for pads, ok in ((601, True), (602, False)):
                    res = nrc.check_drc_parity("fake-cli", spread_path, spread(pads), d, "spread")
                    self.assertEqual((res["original"]["unconnected_count"], res["roundtrip"]["unconnected_count"],
                                      res["parity_ok"]), (600, pads - 1, ok))
                # Copper that disagrees with a full list is an error, not a pass.
                with self.assertRaisesRegex(SystemExit, "but KiCad lists 499"):
                    nrc.check_drc_parity("fake-cli", spread_path, spread(3), d, "spread")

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

    def test_r2_1_padstack_geometry_size_shape_layer_and_rotated_roundrect(self):
        """Regression for Round-2 #1: DSN padstack size, shape, and copper layers must match native pads."""
        pcb_text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
            '\t(layers (0 "F.Cu" signal) (2 "B.Cu" signal))\n'
            '\t(footprint "Lib:Test" (layer "F.Cu") (at 10 10)\n'
            '\t\t(property "Reference" "U1")\n'
            '\t\t(pad "1" smd circle (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net "N1"))\n'
            '\t\t(pad "2" smd roundrect (at 2 0 45) (size 0.4 0.4) (roundrect_rratio 0.25) (layers "F.Cu") (net "N2"))\n'
            '\t\t(pad "3" thru_hole oval (at 4 0 45) (size 1.2 0.6) (drill 0.3) (layers "*.Cu") (net "N3"))\n'
            '\t)\n'
            ')\n'
        )
        # Rotate the actual rounded rectangle and oval with their pins.
        def make_dsn(*, p1_shape="(circle F.Cu 1000)", p3_layers=("F.Cu", "B.Cu")):
            p3_shapes = " ".join(f"(shape (path {l} 600 -300 0 300 0))" for l in p3_layers)
            return (
                '(pcb "ps.dsn" (parser (string_quote ")) (resolution um 10) (unit um)\n'
                '  (structure (layer F.Cu (type signal)) (layer B.Cu (type signal)))\n'
                '  (placement (component "Lib:Test" (place U1 10000 -10000 front 0)))\n'
                '  (library\n'
                '    (image "Lib:Test" (pin "PS1" 1 0 0) (pin "PS2" (rotate 45) 2 2000 0) (pin "PS3" (rotate 45) 3 4000 0))\n'
                f'    (padstack "PS1" (shape {p1_shape}))\n'
                '    (padstack "PS2" (shape (polygon F.Cu 0 -100 -200 100 -200 171 -171 200 -100 200 100 '
                '171 171 100 200 -100 200 -171 171 -200 100 -200 -100 -171 -171)))\n'
                f'    (padstack "PS3" {p3_shapes})\n'
                '  )\n'
                '  (network (net "N1" (pins U1-1)) (net "N2" (pins U1-2)) (net "N3" (pins U1-3)))\n'
                '  (wiring)\n'
                ')\n'
            )

        native = nrc.extract_native_board(pcb_text, board_name="ps_geom")
        ok = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn()))
        self.assertTrue(ok["overall_ok"], ok)
        self.assertTrue(ok["pad_geometry_parity_checked"])
        self.assertTrue(ok["pad_geometry_parity_ok"])

        # Shape mismatch (circle pad exported as rect)
        bad_shape = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(p1_shape="(rect F.Cu -500 -500 500 500)")))
        self.assertFalse(bad_shape["pad_geometry_parity_ok"])
        self.assertFalse(bad_shape["overall_ok"])
        # Size mismatch (circle pad doubled in diameter)
        bad_size = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(p1_shape="(circle F.Cu 2000)")))
        self.assertFalse(bad_size["pad_geometry_parity_ok"])
        self.assertFalse(bad_size["overall_ok"])
        # Copper layer mismatch (through-hole pad missing B.Cu)
        bad_layer = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(p3_layers=("F.Cu",))))
        self.assertFalse(bad_layer["pad_geometry_parity_ok"])
        self.assertFalse(bad_layer["overall_ok"])

    def test_r2_2_wiring_interior_delete_layer_width_and_via_span_size(self):
        """Regression for Round-2 #2: deleted interior track, layer/width change, and via size/span change fail."""
        pcb_text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
            '\t(layers (0 "F.Cu" signal) (1 "In1.Cu" signal) (2 "B.Cu" signal))\n'
            '\t(footprint "Lib:R" (layer "F.Cu") (at 0 0)\n'
            '\t\t(property "Reference" "R1")\n'
            '\t\t(pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net "SIG"))\n'
            '\t\t(pad "2" smd rect (at 20 0) (size 0.5 0.5) (layers "F.Cu") (net "SIG"))\n'
            '\t)\n'
            # Outer bbox segments + interior segment + overlapping wider stub on same net/layer
            '\t(segment (start 0 0) (end 20 0) (width 0.2) (layer "F.Cu") (net "SIG"))\n'
            '\t(segment (start 5 0) (end 15 0) (width 0.4) (layer "F.Cu") (net "SIG"))\n'
            '\t(segment (start 10 -4) (end 10 4) (width 0.2) (layer "F.Cu") (net "SIG"))\n'
            '\t(segment (start 0 -5) (end 20 -5) (width 0.2) (layer "F.Cu") (net "SIG"))\n'
            '\t(segment (start 0 5) (end 20 5) (width 0.2) (layer "F.Cu") (net "SIG"))\n'
            '\t(via (at 10 0) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "SIG"))\n'
            ')\n'
        )
        def make_dsn(*, include_interior=True, seg_layer="F.Cu", stub_w=400, via_size=600, via_layers=("F.Cu", "In1.Cu", "B.Cu")):
            v_shapes = " ".join(f"(circle {l} {via_size})" for l in via_layers)
            interior = f'    (wire (path {seg_layer} 200 10000 4000 10000 -4000) (net "SIG"))\n' if include_interior else ''
            return (
                '(pcb "w.dsn" (parser (string_quote ")) (resolution um 10) (unit um)\n'
                '  (structure (layer F.Cu (type signal)) (layer In1.Cu (type signal)) (layer B.Cu (type signal)))\n'
                '  (placement (component "Lib:R" (place R1 0 0 front 0)))\n'
                '  (library\n'
                '    (image "Lib:R" (pin "P" 1 0 0) (pin "P" 2 20000 0))\n'
                '    (padstack "P" (shape (rect F.Cu -250 -250 250 250)))\n'
                f'    (padstack "V1" {" ".join(f"(shape {s})" for s in [f"(circle {l} {via_size})" for l in via_layers])})\n'
                '  )\n'
                '  (network (net "SIG" (pins R1-1 R1-2)))\n'
                '  (wiring\n'
                '    (wire (path F.Cu 200 0 0 20000 0) (net "SIG"))\n'
                f'    (wire (path F.Cu {stub_w} 5000 0 15000 0) (net "SIG"))\n'
                + interior
                + '    (wire (path F.Cu 200 0 5000 20000 5000) (net "SIG"))\n'
                '    (wire (path F.Cu 200 0 -5000 20000 -5000) (net "SIG"))\n'
                '    (via "V1" 10000 0 (net "SIG"))\n'
                '  )\n'
                ')\n'
            )

        native = nrc.extract_native_board(pcb_text, board_name="wiring_r2")
        self.assertTrue(nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn()))["overall_ok"])
        for tag, kw in [
            ("deleted_interior_track", {"include_interior": False}),
            ("changed_track_layer", {"seg_layer": "B.Cu"}),
            ("changed_track_width", {"stub_w": 200}),
            ("changed_via_size", {"via_size": 900}),
            ("changed_via_span", {"via_layers": ("F.Cu", "In1.Cu")}),
        ]:
            with self.subTest(case=tag):
                res = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(**kw)))
                self.assertFalse(res["existing_copper"]["wiring_parity_ok"], f"{tag} must fail wiring parity")
                self.assertFalse(res["overall_ok"])

    def test_r2_3_and_r2_4_all_net_classes_and_missing_dsn_rules(self):
        """Regressions for Round-2 #3 (non-Default classes like Wide) and #4 (omitted DSN width/clearance)."""
        pcb_text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
            '\t(layers (0 "F.Cu" signal) (2 "B.Cu" signal))\n'
            '\t(footprint "Lib:U" (layer "F.Cu") (at 0 0)\n'
            '\t\t(property "Reference" "U1")\n'
            '\t\t(pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net "SIG_A"))\n'
            '\t\t(pad "2" smd rect (at 2 0) (size 0.5 0.5) (layers "F.Cu") (net "VCC"))\n'
            '\t\t(pad "3" smd rect (at 4 0) (size 0.5 0.5) (layers "F.Cu") (net "GND"))\n'
            '\t)\n'
            ')\n'
        )
        pro_text = json.dumps({
            "board": {"design_settings": {"rules": {"min_track_width": 0.15, "min_clearance": 0.15}}},
            "net_settings": {
                "classes": [
                    {"name": "Default", "priority": 2147483647, "track_width": 0.2, "clearance": 0.15},
                    {"name": "Wide", "priority": 0, "track_width": 0.5, "clearance": 0.4},
                    {"name": "Power", "priority": 1, "track_width": 0.6, "clearance": 0.3},
                ],
                "netclass_patterns": [{"pattern": "V*", "netclass": "Wide"}],
                "netclass_assignments": {"GND": ["Power"]},
            },
        })

        def make_dsn(*, struct_rule="(rule (width 200) (clearance 150))", wide_rule="(width 500) (clearance 400)", include_power=True):
            pwr_cls = '    (class Power "GND" (rule (width 600) (clearance 300)))\n' if include_power else ''
            return (
                '(pcb "cls.dsn" (parser (string_quote ")) (resolution um 10) (unit um)\n'
                f'  (structure (layer F.Cu (type signal)) (layer B.Cu (type signal)) {struct_rule})\n'
                '  (placement (component "Lib:U" (place U1 0 0 front 0)))\n'
                '  (library\n'
                '    (image "Lib:U" (pin "P" 1 0 0) (pin "P" 2 2000 0) (pin "P" 3 4000 0))\n'
                '    (padstack "P" (shape (rect F.Cu -250 -250 250 250)))\n'
                '  )\n'
                '  (network\n'
                '    (net "SIG_A" (pins U1-1)) (net "VCC" (pins U1-2)) (net "GND" (pins U1-3))\n'
                '    (class kicad_default "SIG_A" (rule (width 200) (clearance 150)))\n'
                f'    (class Wide,Default "VCC" (rule {wide_rule}))\n'
                + pwr_cls
                + '  )\n'
                '  (wiring)\n'
                ')\n'
            )

        native = nrc.extract_native_board(pcb_text, board_name="classes_r2", pro_text=pro_text)
        ok = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn()))
        self.assertTrue(ok["overall_ok"], ok["rules"])
        self.assertTrue(ok["rules"]["rules_parity_ok"])

        # Round-2 #3: weakening Wide class or dropping Power class must fail rules parity!
        bad_wide = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(wide_rule="(width 200) (clearance 400)")))
        self.assertFalse(bad_wide["rules"]["rules_parity_ok"])
        self.assertFalse(bad_wide["overall_ok"])
        bad_pwr = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(include_power=False)))
        self.assertFalse(bad_pwr["rules"]["rules_parity_ok"])
        self.assertFalse(bad_pwr["overall_ok"])

        # Round-2 #4: omitting DSN default width/clearance must fail rules parity (never ok: true)!
        missing_rules = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(struct_rule="")))
        self.assertFalse(missing_rules["rules"]["rules_parity_ok"])
        self.assertFalse(missing_rules["overall_ok"])
        self.assertTrue(any("missing DSN default" in m for m in missing_rules["rules"]["rule_mismatches"]))

    def test_r2_6_custom_pad_primitives_bbox_and_overlap(self):
        """Regression for Round-2 #6: custom pad (primitives ...) extend copper beyond anchor size (tigard pattern)."""
        pcb_text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
            '\t(layers (0 "F.Cu" signal) (2 "B.Cu" signal))\n'
            '\t(footprint "Lib:Custom" (layer "F.Cu") (at 10 10)\n'
            '\t\t(property "Reference" "J1")\n'
            # Anchor is only 1.0 x 0.5 mm (Y in [-0.25, +0.25]), but primitives extend Y to [-0.75, +0.75]!
            '\t\t(pad "1" smd custom (at 0 0) (size 1.0 0.5) (layers "F.Cu") (net "GND")\n'
            '\t\t\t(options (clearance outline) (anchor rect))\n'
            '\t\t\t(primitives\n'
            '\t\t\t\t(gr_poly (pts (xy -0.5 -0.75) (xy 0.5 -0.75) (xy 0.5 0.75) (xy -0.5 0.75)) (width 0) (fill yes))\n'
            '\t\t\t)\n'
            '\t\t)\n'
            # Same-net pad at y=0.70 overlaps primitive ([-0.75, +0.75]) but NOT the 0.5 mm anchor ([-0.25, +0.25])!
            '\t\t(pad "2" smd circle (at 0 0.70) (size 0.3 0.3) (layers "F.Cu") (net "GND"))\n'
            # Footprint copper line at y=-0.65 overlaps primitive but NOT the 0.5 mm anchor!
            '\t\t(fp_line (start -0.4 -0.65) (end 0.4 -0.65) (stroke (width 0.1)) (layer "F.Cu"))\n'
            '\t)\n'
            ')\n'
        )
        native = nrc.extract_native_board(pcb_text, board_name="custom_prim")
        p1 = next(p for p in native["_pads"] if p["pad_number"] == "1")
        self.assertAlmostEqual(p1["bbox"][3] - p1["bbox"][1], 1500.0, places=1)
        pad_ov = {(o["pad_a"], o["pad_b"]) for o in native["structural_features"]["overlapping_same_net_pads"]}
        self.assertIn(("J1-1", "J1-2"), pad_ov)
        gfx_ov = {(g["ref"], g["pad"]) for g in native["structural_features"]["footprint_copper_graphic_overlaps"]}
        self.assertIn(("J1", "1"), gfx_ov)

    def test_r2_7_stale_companion_rules_removed_on_reused_workdir(self):
        """Regression for Round-2 #7: reused DRC scratch dir removes stale .kicad_pro/.kicad_dru companions."""
        with tempfile.TemporaryDirectory() as d:
            src_pcb = os.path.join(d, "src.kicad_pcb")
            src_pro = os.path.join(d, "src.kicad_pro")
            src_dru = os.path.join(d, "src.kicad_dru")
            dst_dir = os.path.join(d, "out")
            os.makedirs(dst_dir, exist_ok=True)
            dst_pcb = os.path.join(dst_dir, "board.kicad_pcb")
            dst_pro = os.path.join(dst_dir, "board.kicad_pro")
            dst_dru = os.path.join(dst_dir, "board.kicad_dru")
            with open(src_pcb, "w", encoding="utf-8") as f:
                f.write(_make_kicad10_pcb())
            with open(src_pro, "w", encoding="utf-8") as f:
                f.write("{}")
            with open(src_dru, "w", encoding="utf-8") as f:
                f.write("(version 1)\n")
            nrc._copy_companion_rules(src_pcb, dst_pcb)
            self.assertTrue(os.path.isfile(dst_pro))
            self.assertTrue(os.path.isfile(dst_dru))
            # Remove source companions and re-run into the SAME reused scratch directory
            os.remove(src_pro)
            os.remove(src_dru)
            nrc._copy_companion_rules(src_pcb, dst_pcb)
            self.assertFalse(os.path.exists(dst_pro))
            self.assertFalse(os.path.exists(dst_dru))

    def test_r2_8_literal_at_pad_number_not_mangled(self):
        """Regression for Round-2 #8: unique native pad literally named 'A@1' is never stripped to 'A'."""
        pcb_text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
            '\t(layers (0 "F.Cu" signal) (2 "B.Cu" signal))\n'
            '\t(footprint "Lib:U" (layer "F.Cu") (at 0 0)\n'
            '\t\t(property "Reference" "U1")\n'
            '\t\t(pad "A@1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net "SIG"))\n'
            '\t\t(pad "57" smd rect (at 2 0) (size 0.5 0.5) (layers "F.Cu") (net "GND"))\n'
            '\t\t(pad "57" smd rect (at 4 0) (size 0.5 0.5) (layers "F.Cu") (net "GND"))\n'
            '\t)\n'
            ')\n'
        )
        good_dsn = (
            '(pcb "at.dsn" (parser (string_quote ")) (resolution um 10) (unit um)\n'
            '  (structure (layer F.Cu (type signal)) (layer B.Cu (type signal)))\n'
            '  (placement (component "Lib:U" (place U1 0 0 front 0)))\n'
            '  (library (image "Lib:U" (pin "P" "A@1" 0 0) (pin "P" 57 2000 0) (pin "P" 57@1 4000 0))\n'
            '    (padstack "P" (shape (rect F.Cu -250 -250 250 250))))\n'
            '  (network (net "SIG" (pins U1-"A@1")) (net "GND" (pins U1-57 U1-57@1)))\n'
            '  (wiring)\n'
            ')\n'
        )
        # If DSN wrongly renames unique pad A@1 -> A@2, stripping must NOT hide it!
        bad_dsn = good_dsn.replace('"A@1"', '"A@2"')
        native = nrc.extract_native_board(pcb_text, board_name="literal_at")
        ok = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(good_dsn))
        self.assertTrue(ok["overall_ok"], ok)
        self.assertEqual(ok["structural_deltas"]["dsn_at_mangled_pin_count"], 1)
        self.assertEqual(ok["structural_deltas"]["dsn_at_mangled_pins_sample"], ["U1-57@1"])
        bad = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(bad_dsn))
        self.assertFalse(bad["pad_parity_ok"])
        self.assertFalse(bad["overall_ok"])

    def test_r2_9_and_r2_10_arc_cardinal_extrema_and_per_net_arc_tolerance(self):
        """Regressions for Round-2 #9 (rotated semicircle cardinal extrema) and #10 (per-net arc tolerance)."""
        # 10 mm-radius semicircle centered at (0, 0), rotated 45 deg: passes through 0 deg (10000, 0) & 90 deg (0, 10000)!
        r = 10000.0
        s = r / (2.0 ** 0.5)
        p0 = (s, -s)   # -45 deg
        pm = (s, s)    # +45 deg
        p1 = (-s, s)   # +135 deg
        bbox, length = nrc.arc_world_bbox_and_length_um(p0, pm, p1)
        self.assertAlmostEqual(bbox[0], -s, delta=1.0)
        self.assertAlmostEqual(bbox[1], -s, delta=1.0)
        self.assertAlmostEqual(bbox[2], r, delta=1.0)   # 0 deg cardinal extremum!
        self.assertAlmostEqual(bbox[3], r, delta=1.0)   # 90 deg cardinal extremum!
        self.assertAlmostEqual(length, 3.14159265 * r, delta=5.0)

        # Round-2 #10: a 400 um shift on straight-track net SIG_A must FAIL even though net GND has a native arc!
        native = nrc.extract_native_board(_make_kicad6_pcb(), board_name="arc_tol", pro_text=_make_kicad6_pro())
        shifted_dsn = nrc.extract_dsn_summary(_make_kicad6_dsn(track_end_x_um=30400.0))
        res = nrc.compare_native_vs_dsn(native, shifted_dsn)
        self.assertFalse(res["existing_copper"]["wiring_parity_ok"])
        self.assertFalse(res["overall_ok"])

    def test_r2_5_require_live_fails_when_kr_tests_missing(self):
        """Regression for Round-2 #5: KR_REQUIRE_LIVE=1 fails if KR_TESTS binary is unset/missing."""
        live = LiveCorpusAndKiCadTests("test_all_21_krt_corpus_boards_lossless_and_structural_features")
        with mock.patch.object(sys.modules[__name__], "REQUIRE_LIVE", True), \
             mock.patch.object(sys.modules[__name__], "KR_TESTS_EXE", ""), \
             mock.patch.object(nrc, "discover_krt_boards", return_value=["b.kicad_pcb"] * 21):
            with self.assertRaises(AssertionError) as ctx:
                live.test_all_21_krt_corpus_boards_lossless_and_structural_features()
            self.assertIn("KR_TESTS", str(ctx.exception))

    def test_r3_1_quoted_locked_pad_number_not_treated_as_bare_flag(self):
        """Regression for Round-3 #1: quoted pad number 'locked' is not a bare locked flag."""
        pcb_text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
            '\t(layers (0 "F.Cu" signal) (2 "B.Cu" signal))\n'
            '\t(footprint "Lib:U" (layer "F.Cu") (at 0 0)\n'
            '\t\t(property "Reference" "U1")\n'
            '\t\t(pad "locked" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "N1"))\n'
            '\t\t(pad "locked" smd rect (locked no) (at 2 0) (size 1 1) (layers "F.Cu") (net "N2"))\n'
            '\t\t(pad "locked" smd rect (locked yes) (at 4 0) (size 1 1) (layers "F.Cu") (net "N3"))\n'
            '\t\t(pad "1" smd rect locked (at 6 0) (size 1 1) (layers "F.Cu") (net "N4"))\n'
            '\t)\n'
            ')\n'
        )
        native = nrc.extract_native_board(pcb_text, board_name="quoted_locked")
        pads = native["_pads"]
        self.assertEqual([p["locked"] for p in pads], [False, False, True, True])
        self.assertEqual(native["counts"]["locked_bare"], 1)

    def test_r3_2_cpp_crosscheck_pad_geometry_and_unchecked_features(self):
        """Regression for Round-3 #2: C++ cross-check compares pad copper geometry & flags unchecked features."""
        pcb_text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
            '\t(layers (0 "F.Cu" signal) (2 "B.Cu" signal))\n'
            '\t(footprint "Lib:C" (layer "F.Cu") (at 10 10)\n'
            '\t\t(property "Reference" "J1")\n'
            '\t\t(pad "1" smd rect (at 0 0) (size 1.0 0.6) (layers "F.Cu") (net "SIG"))\n'
            '\t\t(pad "2" smd custom (at 4 0) (size 1.0 0.5) (layers "F.Cu") (net "GND")\n'
            '\t\t\t(options (clearance outline) (anchor rect))\n'
            '\t\t\t(primitives (gr_poly (pts (xy -0.5 -0.75) (xy 0.5 -0.75) (xy 0.5 0.75) (xy -0.5 0.75)) (width 0) (fill yes)))\n'
            '\t\t)\n'
            '\t)\n'
            '\t(arc (start 10 10) (mid 12 11) (end 14 10) (width 0.2) (layer "F.Cu") (net "SIG"))\n'
            ')\n'
        )
        native = nrc.extract_native_board(pcb_text, board_name="cpp_geom")
        with tempfile.TemporaryDirectory() as d:
            pcb_path = os.path.join(d, "cpp_geom.kicad_pcb")
            with open(pcb_path, "w", encoding="utf-8") as f:
                f.write(pcb_text)
            good_cpp = {
                "format_version": native["format_version"],
                "uses_named_nets": native["uses_named_nets"],
                "zero_edit_byte_identical": True,
                "add_remove_byte_identical": True,
                "copper_layers": native["copper_layers"],
                "supported_features": {"routed_arcs": False, "custom_pad_primitives": False},
                "counts": {"footprints": 1, "segments": 0, "arcs": 0, "vias": 0, "zones": 0},
                "pads": [
                    {
                        "ref": "J1", "pad": "1", "net": "SIG", "pad_shape": "rect",
                        "x_um": 10000.0, "y_um": 10000.0, "size_x_um": 1000.0, "size_y_um": 600.0,
                        "rotation_deg": 0.0, "copper_layers": ["F.Cu"],
                        "copper_bbox_um": [9500.0, 9700.0, 10500.0, 10300.0], "locked": False,
                    },
                    {
                        "ref": "J1", "pad": "2", "net": "GND", "pad_shape": "custom",
                        "x_um": 14000.0, "y_um": 10000.0, "size_x_um": 1000.0, "size_y_um": 500.0,
                        "rotation_deg": 0.0, "copper_layers": ["F.Cu"],
                        "copper_bbox_um": [13500.0, 9750.0, 14500.0, 10250.0], "locked": False,
                    },
                ],
            }

            def fake_dump(payload):
                def _run(cmd, timeout=120.0, env=None):
                    with open(env["KR_DUMP_PCB_OUT"], "w", encoding="utf-8") as fout:
                        json.dump(payload, fout)
                    return mock.Mock(returncode=0, stdout="", stderr="")
                return _run

            with mock.patch.object(nrc, "_run_cmd", side_effect=fake_dump(good_cpp)):
                res = nrc.cross_check_cpp_parser("fake_kr_tests", pcb_path, native, d, "cpp_geom")
            self.assertTrue(res["parity_ok"])
            self.assertTrue(res["pad_geometry_checked"])
            self.assertFalse(res["routed_arcs_checked"])
            self.assertFalse(res["custom_pad_primitives_checked"])
            self.assertEqual(len(res["unchecked_production_features"]), 2)

            # Corrupt C++ copper bbox -> must fail parity!
            bad_cpp = json.loads(json.dumps(good_cpp))
            bad_cpp["pads"][0]["copper_bbox_um"] = [9500.0, 9700.0, 11500.0, 10300.0]
            with mock.patch.object(nrc, "_run_cmd", side_effect=fake_dump(bad_cpp)):
                res_bad = nrc.cross_check_cpp_parser("fake_kr_tests", pcb_path, native, d, "cpp_geom")
            self.assertFalse(res_bad["parity_ok"])

    def test_r3_3_and_r3_4_and_r3_10_and_r3_11_padstack_circle_per_layer_all_missing_and_centre(self):
        """Regressions for Round-3 #3 (45 deg circle), #4 (per-layer geometry), #10 (all missing), #11 (centre shift)."""
        pcb_text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
            '\t(layers (0 "F.Cu" signal) (2 "B.Cu" signal))\n'
            '\t(footprint "Lib:Pads" (layer "F.Cu") (at 10 10 45)\n'
            '\t\t(property "Reference" "U1")\n'
            '\t\t(pad "1" smd circle (at 0 0 45) (size 1.0 1.0) (layers "F.Cu") (net "N1"))\n'
            '\t\t(pad "2" thru_hole circle (at 3 0 45) (size 1.0 1.0) (drill 0.5) (layers "*.Cu") (net "N2"))\n'
            '\t)\n'
            '\t(footprint "Lib:Rect" (layer "F.Cu") (at 20 10 0)\n'
            '\t\t(property "Reference" "U2")\n'
            '\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net "N3"))\n'
            '\t)\n'
            ')\n'
        )
        def make_dsn(*, bcu_dia=1000, rect_coords="-500 -500 500 500", omit_all_padstacks=False):
            pstacks = "" if omit_all_padstacks else (
                '    (padstack "P_CIR" (shape (circle F.Cu 1000)))\n'
                f'    (padstack "P_TH" (shape (circle F.Cu 1000)) (shape (circle B.Cu {bcu_dia})))\n'
                f'    (padstack "P_RECT" (shape (rect F.Cu {rect_coords})))\n'
            )
            return (
                '(pcb "r3_ps.dsn" (parser (string_quote ")) (resolution um 10) (unit um)\n'
                '  (structure (layer F.Cu (type signal)) (layer B.Cu (type signal)))\n'
                '  (placement\n'
                '    (component "Lib:Pads" (place U1 10000 -10000 front 45))\n'
                '    (component "Lib:Rect" (place U2 20000 -10000 front 0))\n'
                '  )\n'
                '  (library\n'
                '    (image "Lib:Pads" (pin "P_CIR" 1 0 0) (pin "P_TH" 2 3000 0))\n'
                '    (image "Lib:Rect" (pin "P_RECT" 1 0 0))\n'
                + pstacks
                + '  )\n'
                '  (network (net "N1" (pins U1-1)) (net "N2" (pins U1-2)) (net "N3" (pins U2-1)))\n'
                '  (wiring)\n'
                ')\n'
            )

        native = nrc.extract_native_board(pcb_text, board_name="r3_ps")
        # Round-3 #3: 45-degree circular pad passes with exact 1000x1000 diameter (not 1414.2 um)!
        ok = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn()))
        self.assertTrue(ok["overall_ok"], ok)
        self.assertTrue(ok["pad_geometry_parity_ok"])

        # Round-3 #4: shrinking B.Cu circle to 100 um while F.Cu stays 1000 um must FAIL per-layer geometry!
        bad_back = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(bcu_dia=100)))
        self.assertFalse(bad_back["pad_geometry_parity_ok"])
        self.assertFalse(bad_back["overall_ok"])
        self.assertTrue(any("layer B.Cu" in m["reason"] for m in bad_back["pad_geometry_mismatches"]))

        # Round-3 #10: omitting ALL padstacks must still enable pad_geometry_parity_checked and FAIL!
        all_missing = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(omit_all_padstacks=True)))
        self.assertTrue(all_missing["pad_geometry_parity_checked"])
        self.assertFalse(all_missing["pad_geometry_parity_ok"])
        self.assertFalse(all_missing["overall_ok"])

        # Round-3 #11: translating 1 mm rect by +1 mm in X keeps size/shape/layer/pin-pos identical, but FAILS centre check!
        shifted_rect = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(rect_coords="500 -500 1500 500")))
        self.assertTrue(shifted_rect["pad_position_parity_ok"])
        self.assertFalse(shifted_rect["pad_geometry_parity_ok"])
        self.assertFalse(shifted_rect["overall_ok"])
        self.assertTrue(any("centre delta" in m["reason"] for m in shifted_rect["pad_geometry_mismatches"]))

    def test_r3_5_and_r3_6_unresolved_via_padstack_and_arc_net_straight_segments(self):
        """Regressions for Round-3 #5 (unresolved via padstack) and #6 (straight segment & arc width on arc-bearing net)."""
        pcb_text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
            '\t(layers (0 "F.Cu" signal) (2 "B.Cu" signal))\n'
            '\t(footprint "Lib:R" (layer "F.Cu") (at 0 0)\n'
            '\t\t(property "Reference" "R1")\n'
            '\t\t(pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net "SIG"))\n'
            '\t\t(pad "2" smd rect (at 20 0) (size 0.5 0.5) (layers "F.Cu") (net "SIG"))\n'
            '\t)\n'
            '\t(segment (start 0 0) (end 10 0) (width 0.2) (layer "F.Cu") (net "SIG"))\n'
            '\t(arc (start 10 0) (mid 15 2) (end 20 0) (width 0.2) (layer "F.Cu") (net "SIG"))\n'
            '\t(via (at 10 0) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "SIG"))\n'
            ')\n'
        )
        def make_dsn(*, include_via_ps=True, straight_w=200, arc_w=200):
            vps = '    (padstack "V600" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)))\n' if include_via_ps else ""
            return (
                '(pcb "r3_w.dsn" (parser (string_quote ")) (resolution um 10) (unit um)\n'
                '  (structure (layer F.Cu (type signal)) (layer B.Cu (type signal)))\n'
                '  (placement (component "Lib:R" (place R1 0 0 front 0)))\n'
                '  (library\n'
                '    (image "Lib:R" (pin "P" 1 0 0) (pin "P" 2 20000 0))\n'
                '    (padstack "P" (shape (rect F.Cu -250 -250 250 250)))\n'
                + vps
                + '  )\n'
                '  (network (net "SIG" (pins R1-1 R1-2)))\n'
                '  (wiring\n'
                f'    (wire (path F.Cu {straight_w} 0 0 10000 0) (net "SIG"))\n'
                f'    (wire (path F.Cu {arc_w} 10000 0 12500 -1555 15000 -2000 17500 -1555 20000 0) (net "SIG"))\n'
                '    (via "V600" 10000 0 (net "SIG"))\n'
                '  )\n'
                ')\n'
            )

        native = nrc.extract_native_board(pcb_text, board_name="r3_w")
        self.assertTrue(nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn()))["overall_ok"])
        # The arc tolerance cannot hide extra DSN copper next to the straight track.
        spur = '(wire (path F.Cu 200 1000 -300 1500 -300) (net "SIG"))'
        extra = make_dsn().replace("(wiring", "(wiring " + spur)
        bad = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(extra))
        self.assertIn("DSN track coverage", bad["existing_copper"]["wiring_mismatches"][0])
        # Round-3 #5: missing via padstack in DSN fails wiring parity!
        bad_via = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(include_via_ps=False)))
        self.assertFalse(bad_via["existing_copper"]["wiring_parity_ok"])
        self.assertFalse(bad_via["overall_ok"])
        # Round-3 #6: changing straight segment width 200->400 um on an arc-bearing net FAILS wiring parity!
        bad_sw = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(straight_w=400)))
        self.assertFalse(bad_sw["existing_copper"]["wiring_parity_ok"])
        self.assertFalse(bad_sw["overall_ok"])
        # Round-3 #6: changing arc width 200->400 um FAILS wiring parity!
        bad_aw = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(make_dsn(arc_w=400)))
        self.assertFalse(bad_aw["existing_copper"]["wiring_parity_ok"])
        self.assertFalse(bad_aw["overall_ok"])

    def test_r3_7_and_r3_8_board_min_floors_and_custom_dru_rules(self):
        """Regressions for Round-3 #7 (board min floors) and #8 (custom .kicad_dru rules)."""
        raw = _make_kicad6_pcb()
        pro_floor = json.dumps({
            "board": {"design_settings": {"rules": {"min_track_width": 0.15, "min_clearance": 0.30}}},
            "net_settings": {"classes": [{"name": "Default", "track_width": 0.2, "clearance": 0.15}]},
        })
        # Round-3 #7: board min_clearance 300 um > Default 150 um & DSN 150 um -> NEVER rules_parity_ok: True!
        nat_floor = nrc.extract_native_board(raw, board_name="floor_only", pro_text=pro_floor)
        res_unrep = nrc.compare_native_vs_dsn(nat_floor, nrc.extract_dsn_summary(_make_kicad6_dsn(clearance_um=150.0)))
        self.assertFalse(res_unrep["rules"]["rules_parity_checked"])
        self.assertIsNone(res_unrep["rules"]["rules_parity_ok"])
        self.assertEqual(res_unrep["rules"]["rules_unchecked_reason"], "board_min_floor_exceeds_dsn")
        self.assertTrue(res_unrep["rules"]["unrepresented_board_floors"])

        # When DSN carries the 300 um floor, rules parity is checked and True!
        res_floor_ok = nrc.compare_native_vs_dsn(nat_floor, nrc.extract_dsn_summary(_make_kicad6_dsn(clearance_um=300.0)))
        self.assertTrue(res_floor_ok["rules"]["rules_parity_checked"])
        self.assertTrue(res_floor_ok["rules"]["rules_parity_ok"])

        # When DSN is below even the class clearance (100 um), rules parity FAILS!
        res_floor_bad = nrc.compare_native_vs_dsn(nat_floor, nrc.extract_dsn_summary(_make_kicad6_dsn(clearance_um=100.0)))
        self.assertTrue(res_floor_bad["rules"]["rules_parity_checked"])
        self.assertFalse(res_floor_bad["rules"]["rules_parity_ok"])
        self.assertFalse(res_floor_bad["overall_ok"])

        # Round-3 #8: custom .kicad_dru 0.5 mm clearance floor against 150 um DSN -> NEVER rules_parity_ok: True!
        dru = '(version 1)\n(rule "hv_clearance" (constraint clearance (min 0.5mm)))\n'
        nat_dru = nrc.extract_native_board(raw, board_name="with_dru", pro_text=_make_kicad6_pro(), dru_text=dru)
        res_dru = nrc.compare_native_vs_dsn(nat_dru, nrc.extract_dsn_summary(_make_kicad6_dsn(clearance_um=150.0)))
        self.assertFalse(res_dru["rules"]["rules_parity_checked"])
        self.assertIsNone(res_dru["rules"]["rules_parity_ok"])
        self.assertFalse(res_dru["rules"]["custom_dru_parity_checked"])
        self.assertEqual(res_dru["rules"]["rules_unchecked_reason"], "custom_dru_rules_unrepresentable_in_dsn")
        self.assertEqual(res_dru["rules"]["custom_dru_rule_names"], ["hv_clearance"])

        # Both board floor + custom DRU together
        nat_both = nrc.extract_native_board(raw, board_name="both", pro_text=pro_floor, dru_text=dru)
        res_both = nrc.compare_native_vs_dsn(nat_both, nrc.extract_dsn_summary(_make_kicad6_dsn(clearance_um=150.0)))
        self.assertFalse(res_both["rules"]["rules_parity_checked"])
        self.assertEqual(res_both["rules"]["rules_unchecked_reason"], "board_min_floor_and_custom_dru_unrepresentable_in_dsn")

    def test_offset_copper_controls_overlap_and_custom_primitives(self):
        for shape in ("circle", "oval", "rect", "custom"):
            with self.subTest(shape=shape):
                raw = f"""(kicad_pcb (version 20260206)
                  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
                  (footprint "Offset" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
                    (pad "1" thru_hole {shape} (at 0 0 90) (size 0.4 0.4)
                      (drill 0.1 (offset 1 0)) (layers "*.Cu") (net "N")
                      (options (anchor circle))
                      (primitives (gr_line (start 0 0) (end 1 0) (width 0.2))))
                    (pad "2" smd rect (at 0 -1) (size 0.2 0.2) (layers "F.Cu") (net "N"))
                    (pad "3" smd rect (at 0 -2) (size 0.2 0.2) (layers "F.Cu") (net "N"))
                    (pad "4" smd rect (at 0 0) (size 0.2 0.2) (layers "F.Cu") (net "N"))
                    (fp_rect (start -0.4 -1.4) (end 0.4 -0.6) (fill solid) (layer "F.Cu"))))"""
                native = nrc.extract_native_board(raw, board_name="offset")
                pad, peer, tip, drill = native["_pads"]
                self.assertEqual((pad["x_um"], pad["y_um"]), (10000, 10000))
                self.assertTrue(nrc.pads_copper_overlap(peer, pad))
                self.assertFalse(nrc.pads_copper_overlap(pad, drill))
                self.assertEqual(nrc.pads_copper_overlap(pad, tip), shape == "custom")
                sf = native["structural_features"]
                self.assertTrue(sf["overlapping_same_net_pads"][0]["coincident"])
                self.assertIn("1", [g["pad"] for g in sf["footprint_copper_graphic_overlaps"]])

    def test_via_diameters_on_each_layer_and_encoded_drill(self):
        native = nrc.extract_native_board(_make_kicad6_pcb(), board_name="via")
        dsn = _make_kicad6_dsn()
        for old, new, reason in (
            ("circle B.Cu 600", "circle B.Cu 400", "layer 'B.Cu'"),
            ("circle B.Cu 600", "circle B.Cu 600 200 0", "via copper"),
            ("600:300_um", "600:200_um", "via drill"),
            ("600:300_um", "0.6:0.2_mm", "via drill"),
            ("600:300_um", "0.06:0.02_cm", "via drill"),
        ):
            with self.subTest(new=new):
                result = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(dsn.replace(old, new)))
                self.assertFalse(result["overall_ok"])
                self.assertIn(reason, result["existing_copper"]["wiring_mismatches"][0])

        unnamed = dsn.replace("Via[0-1]_600:300_um", "V1")
        result = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(unnamed))
        self.assertEqual(result["existing_copper"]["unchecked_via_drills"], ["V1"])

    def test_track_intervals_allow_splits_but_reject_gaps_and_width_changes(self):
        native = nrc.extract_native_board(_make_kicad6_pcb(), board_name="split")
        original = "(wire (path F.Cu 200 10000 -19000 30000 -20000) (net \"SIG_A\"))"
        for end, width, expected in ((14000, 200, True), (13700, 200, False), (14000, 300, False)):
            with self.subTest(end=end, width=width):
                split = (f'(wire (path F.Cu {width} {end} -{19000 + (end - 10000) / 20} 10000 -19000) (net "SIG_A"))'
                         '(wire (path F.Cu 200 14000 -19200 30000 -20000) (net "SIG_A"))')
                dsn = nrc.extract_dsn_summary(_make_kicad6_dsn().replace(original, split))
                result = nrc.compare_native_vs_dsn(native, dsn)
                self.assertEqual(result["existing_copper"]["wiring_parity_ok"], expected)

        # A duplicate interval masks the gap in the total length and at the midpoint.
        gap = ('(wire (path F.Cu 200 10000 -19000 15000 -19250) (net "SIG_A"))'
               '(wire (path F.Cu 200 20000 -19500 30000 -20000) (net "SIG_A"))'
               '(wire (path F.Cu 200 20000 -19500 25000 -19750) (net "SIG_A"))')
        dsn = nrc.extract_dsn_summary(_make_kicad6_dsn().replace(original, gap))
        result = nrc.compare_native_vs_dsn(native, dsn)
        self.assertFalse(result["existing_copper"]["wiring_parity_ok"])

    def test_submicron_track_can_round_to_one_dsn_point(self):
        point = dict(x0_um=0, y0_um=0, x1_um=0, y1_um=0, width_um=400)
        track = dict(point, x0_um=0.152, x1_um=0.150)
        self.assertTrue(nrc._track_covered(track, [point]))
        self.assertTrue(nrc._track_covered(point, [track]))
        self.assertFalse(nrc._track_covered(track, [dict(point, width_um=200)]))

    def test_partial_classes_supply_properties_in_priority_order_then_default(self):
        project = {"net_settings": {
            "classes": [{"name": "Default", "track_width": 0.2, "clearance": 0.15},
                        {"name": "Wide", "priority": 1, "track_width": 0.4},
                        {"name": "Gap", "priority": 2, "track_width": 0.6, "clearance": 0.3}],
            "netclass_assignments": {"SIG_A": ["Gap"]},
            "netclass_patterns": [{"pattern": "SIG*", "netclass": "Wide"}]}}
        native = nrc.extract_native_board(_make_kicad6_pcb(), board_name="rules", pro_text=json.dumps(project))
        for gap, expected in ((300, True), (150, False)):
            dsn = _make_kicad6_dsn().replace('kicad_default "SIG_A" "GND"',
                f'Wide "SIG_A" (rule (width 400) (clearance {gap}))) (class kicad_default "GND"')
            result = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(dsn))
            self.assertEqual(result["rules"]["rules_parity_ok"], expected)
        pro = native["rules"]["project"]
        self.assertEqual(nrc._resolve_pro_net_class(pro, "SIG_B")["clearance_um"], 150)

    def test_missing_dsn_placement_or_images_is_incomplete(self):
        native = nrc.extract_native_board(_make_kicad6_pcb(), board_name="missing")
        for section in ("placement", "image"):
            with self.subTest(section=section):
                dsn = _make_kicad6_dsn().replace("(" + section, "(omitted")
                result = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(dsn))
                self.assertFalse(result["overall_ok"])
                self.assertIsNone(result["pad_position_parity_ok"])
                self.assertEqual(result["pad_position_unchecked_reason"], "missing_placement_or_image")

    def test_placed_polygon_must_match_the_rotated_pad_inside_its_bounds(self):
        native = nrc.extract_native_board(_make_kicad6_pcb(), board_name="outline")
        for coords, expected in (("-500 -300 -500 300 500 300 500 -300", True),
                                 ("-500 0 0 300 500 0 0 -300", False),
                                 ("-500 -300 -500 300 500 300 500 -300 0 0", False)):
            dsn = _make_kicad6_dsn().replace("rect F.Cu -500 -300 500 300", "polygon F.Cu 0 " + coords)
            result = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(dsn))
            self.assertEqual(result["pad_geometry_parity_ok"], expected)
        custom = _make_kicad6_pcb().replace('pad "2" smd rect', 'pad "2" smd custom')
        native = nrc.extract_native_board(custom, board_name="custom")
        result = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(_make_kicad6_dsn()))
        self.assertFalse(result["pad_geometry_parity_checked"])
        self.assertIsNone(result["pad_geometry_parity_ok"])
        self.assertIn("J1-2 F.Cu (custom)", result["unchecked_pad_outlines"])

    def test_r3_9_genuine_native_ref_ending_in_underscore_n_preserved(self):
        """Regression for Round-3 #9: genuine TP4_2 alongside duplicated TP4 is never rewritten to TP4."""
        pcb_text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
            '\t(layers (0 "F.Cu" signal) (2 "B.Cu" signal))\n'
            '\t(footprint "TP:P" (layer "F.Cu") (at 0 0) (property "Reference" "TP4")\n'
            '\t\t(pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net "GND")))\n'
            '\t(footprint "TP:P" (layer "F.Cu") (at 2 0) (property "Reference" "TP4")\n'
            '\t\t(pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net "GND")))\n'
            '\t(footprint "TP:P" (layer "F.Cu") (at 4 0) (property "Reference" "TP4_2")\n'
            '\t\t(pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net "GND")))\n'
            ')\n'
        )
        dsn_text = (
            '(pcb "tp.dsn" (parser (string_quote ")) (resolution um 10) (unit um)\n'
            '  (structure (layer F.Cu (type signal)) (layer B.Cu (type signal)))\n'
            '  (placement (component "TP:P" (place TP4 0 0 front 0) (place TP4_1 2000 0 front 0) (place TP4_2 4000 0 front 0)))\n'
            '  (library (image "TP:P" (pin "P" 1 0 0)) (padstack "P" (shape (circle F.Cu 800))))\n'
            '  (network (net "GND" (pins TP4-1 TP4_1-1 TP4_2-1)))\n'
            '  (wiring)\n'
            ')\n'
        )
        native = nrc.extract_native_board(pcb_text, board_name="tp_ref")
        res = nrc.compare_native_vs_dsn(native, nrc.extract_dsn_summary(dsn_text))
        self.assertTrue(res["overall_ok"], res)
        self.assertEqual(res["structural_deltas"]["dsn_duplicate_ref_mangled_pins"], ["TP4_1-1"])


class LiveCorpusAndKiCadTests(unittest.TestCase):
    def test_all_21_krt_corpus_boards_lossless_and_structural_features(self):
        krt_boards = nrc.discover_krt_boards()
        if len(krt_boards) != 21:
            if REQUIRE_LIVE:
                self.fail(f"KR_REQUIRE_LIVE=1 but expected 21 KRT corpus boards, found {len(krt_boards)}")
            self.skipTest(f"expected 21 KRT corpus boards, found {len(krt_boards)}")

        kr_exe = KR_TESTS_EXE if (KR_TESTS_EXE and os.path.isfile(KR_TESTS_EXE)) else None
        if REQUIRE_LIVE and not kr_exe:
            self.fail(f"KR_REQUIRE_LIVE=1 but KR_TESTS binary is unset or missing: {KR_TESTS_EXE!r}")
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
        kr_exe = KR_TESTS_EXE if (KR_TESTS_EXE and os.path.isfile(KR_TESTS_EXE)) else None
        if REQUIRE_LIVE and not kr_exe:
            missing.append(f"KR_TESTS binary ({KR_TESTS_EXE!r})")
        if missing:
            msg = "live 29-board prerequisites missing: " + ", ".join(missing)
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but " + msg)
            self.skipTest(msg)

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
