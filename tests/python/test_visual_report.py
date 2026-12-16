#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and live KiCad 10.0.8 integration tests for `tools/visual_report.py`."""
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
HIDDEN = os.path.join(TOOLS, "hidden.py")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import visual_report as vr  # noqa: E402


def _extract_svgs(html_text):
    """Extract all inline `<svg ...>...</svg>` blocks and assert every one is valid XML."""
    svgs = re.findall(r"<svg\b[^>]*>.*?</svg>", html_text, flags=re.S)
    parsed = []
    for raw in svgs:
        parsed.append(ET.fromstring(raw))
    return svgs, parsed


def _make_synthetic_4layer_pcb(
    *,
    routed=True,
    include_oversized_drill=True,
    include_split_zones=True,
    inline_kicad10_nets=False,
):
    """Build a realistic synthetic 4-layer KiCad PCB with GND + split +3V3/+1V2 planes."""
    net_defs = [
        (0, ""),
        (1, "GND"),
        (2, "+3V3"),
        (3, "+1V2"),
        (4, "SIG_A"),
        (5, "SIG_B"),
    ]
    net_id = {name: i for i, name in net_defs}

    def net_expr(name, for_pad=False):
        if inline_kicad10_nets:
            return f'(net "{name}")'
        nid = net_id[name]
        if for_pad:
            return f'(net {nid} "{name}")'
        return f"(net {nid})"

    net_block = "" if inline_kicad10_nets else "\n".join(
        f'\t(net {i} "{name}")' for i, name in net_defs
    )

    zones = []
    if include_split_zones:
        # Solid GND plane on In1.Cu
        zones.append(f"""\t(zone
\t\t{net_expr("GND")}
\t\t(net_name "GND")
\t\t(layer "In1.Cu")
\t\t(uuid "z-gnd-in1")
\t\t(polygon (pts (xy 1 1) (xy 47 1) (xy 47 29) (xy 1 29)))
\t\t(filled_polygon
\t\t\t(layer "In1.Cu")
\t\t\t(pts (xy 1.5 1.5) (xy 46.5 1.5) (xy 46.5 28.5) (xy 1.5 28.5))
\t\t)
\t)""")
        # Split +3V3 left half on In2.Cu
        zones.append(f"""\t(zone
\t\t{net_expr("+3V3")}
\t\t(net_name "+3V3")
\t\t(layer "In2.Cu")
\t\t(uuid "z-3v3-in2")
\t\t(polygon (pts (xy 1 1) (xy 23 1) (xy 23 29) (xy 1 29)))
\t\t(filled_polygon
\t\t\t(layer "In2.Cu")
\t\t\t(pts (xy 1.5 1.5) (xy 22.5 1.5) (xy 22.5 28.5) (xy 1.5 28.5))
\t\t)
\t)""")
        # Split +1V2 right half on In2.Cu
        zones.append(f"""\t(zone
\t\t{net_expr("+1V2")}
\t\t(net_name "+1V2")
\t\t(layer "In2.Cu")
\t\t(uuid "z-1v2-in2")
\t\t(polygon (pts (xy 25 1) (xy 47 1) (xy 47 29) (xy 25 29)))
\t\t(filled_polygon
\t\t\t(layer "In2.Cu")
\t\t\t(pts (xy 25.5 1.5) (xy 46.5 1.5) (xy 46.5 28.5) (xy 25.5 28.5))
\t\t)
\t)""")
        # A keepout zone that must NOT be treated as copper fill
        zones.append("""\t(zone
\t\t(net 0)
\t\t(net_name "")
\t\t(layer "F.Cu")
\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))
\t\t(polygon (pts (xy 40 2) (xy 45 2) (xy 45 5) (xy 40 5)))
\t)""")

    tracks = []
    vias = []
    if routed:
        tracks.extend([
            f'\t(segment (start 10 10) (end 20 10) (width 0.25) (layer "F.Cu") {net_expr("SIG_A")} (uuid "seg-siga-1"))',
            f'\t(segment (start 20 10) (end 26 14) (width 0.25) (layer "F.Cu") {net_expr("SIG_A")} (uuid "seg-siga-2"))',
            f'\t(segment (start 10 14) (end 26 14.3) (width 0.25) (layer "F.Cu") {net_expr("SIG_B")} (uuid "seg-sigb-1"))',
            f'\t(segment (start 8 20) (end 14 20) (width 0.5) (layer "B.Cu") {net_expr("+3V3")} (uuid "seg-3v3-1"))',
            f'\t(arc (start 28 20) (mid 31 22) (end 34 20) (width 0.35) (layer "B.Cu") {net_expr("+1V2")} (uuid "arc-1v2-1"))',
        ])
        vias.extend([
            f'\t(via (at 14 20) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") {net_expr("+3V3")} (uuid "via-3v3-1"))',
            f'\t(via (at 34 20) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") {net_expr("+1V2")} (uuid "via-1v2-1"))',
            f'\t(via (at 24 22) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") {net_expr("GND")} (uuid "via-gnd-1"))',
        ])

    hole_fp = ""
    if include_oversized_drill:
        hole_fp = """\t(footprint "MountingHole:MH_9.4mm"
\t\t(layer "F.Cu")
\t\t(at 40 22 0)
\t\t(uuid "fp-h1")
\t\t(property "Reference" "H1" (at 0 -5 0) (layer "F.SilkS"))
\t\t(property "Value" "MH_9.4" (at 0 5 0) (layer "F.Fab"))
\t\t(pad "1" np_thru_hole circle (at 0 0) (size 9.4 9.4) (drill 9.4) (layers "*.Cu" "*.Mask") (uuid "pad-h1-1"))
\t)"""

    return f"""(kicad_pcb
\t(version 20250907)
\t(generator "pcbnew")
\t(layers
\t\t(0 "F.Cu" signal)
\t\t(4 "In1.Cu" power)
\t\t(6 "In2.Cu" power)
\t\t(2 "B.Cu" signal)
\t\t(44 "Edge.Cuts" user)
\t)
\t(setup
\t\t(stackup
\t\t\t(layer "F.Cu" (type "copper") (thickness 0.035))
\t\t\t(layer "In1.Cu" (type "copper") (thickness 0.070))
\t\t\t(layer "In2.Cu" (type "copper") (thickness 0.070))
\t\t\t(layer "B.Cu" (type "copper") (thickness 0.035))
\t\t)
\t)
{net_block}
\t(gr_line (start 2 0) (end 48 0) (layer "Edge.Cuts"))
\t(gr_line (start 48 0) (end 48 30) (layer "Edge.Cuts"))
\t(gr_line (start 48 30) (end 0 30) (layer "Edge.Cuts"))
\t(gr_line (start 0 30) (end 0 2) (layer "Edge.Cuts"))
\t(gr_arc (start 0 2) (mid 0.586 0.586) (end 2 0) (layer "Edge.Cuts"))
\t(footprint "Pkg:IC_4"
\t\t(layer "F.Cu")
\t\t(at 10 12 90)
\t\t(uuid "fp-u1")
\t\t(property "Reference" "U1" (at 0 -3 0) (layer "F.SilkS"))
\t\t(property "Value" "REG" (at 0 3 0) (layer "F.Fab"))
\t\t(pad "1" smd roundrect (at -2 0 90) (size 1.0 0.6) (roundrect_rratio 0.25) (layers "F.Cu" "F.Mask") {net_expr("SIG_A", True)} (uuid "pad-u1-1"))
\t\t(pad "2" smd rect (at 2 0 90) (size 1.0 0.6) (layers "F.Cu" "F.Mask") {net_expr("SIG_B", True)} (uuid "pad-u1-2"))
\t\t(pad "3" thru_hole oval (at 0 -4 90) (size 1.8 1.2) (drill oval 0.9 0.5) (layers "*.Cu" "*.Mask") {net_expr("+3V3", True)} (uuid "pad-u1-3"))
\t\t(pad "4" thru_hole circle (at 0 4 90) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") {net_expr("GND", True)} (uuid "pad-u1-4"))
\t)
\t(footprint "Pkg:IC_2"
\t\t(layer "F.Cu")
\t\t(at 28 14 0)
\t\t(uuid "fp-u2")
\t\t(property "Reference" "U2" (at 0 -3 0) (layer "F.SilkS"))
\t\t(property "Value" "FPGA" (at 0 3 0) (layer "F.Fab"))
\t\t(pad "1" smd rect (at -2 0) (size 0.9 0.9) (layers "F.Cu") {net_expr("SIG_A", True)} (uuid "pad-u2-1"))
\t\t(pad "2" smd rect (at -2 2) (size 0.9 0.9) (layers "F.Cu") {net_expr("SIG_B", True)} (uuid "pad-u2-2"))
\t\t(pad "3" thru_hole circle (at 4 6) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") {net_expr("+1V2", True)} (uuid "pad-u2-3"))
\t\t(pad "4" thru_hole circle (at 4 -6) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") {net_expr("GND", True)} (uuid "pad-u2-4"))
\t)
{hole_fp}
{chr(10).join(tracks)}
{chr(10).join(vias)}
{chr(10).join(zones)}
)
"""


def _make_synthetic_drc(leak_path=r"C:\Users\secret_user\projects\secret_board.kicad_pcb"):
    return {
        "coordinate_units": "mm",
        "source": leak_path,
        "kicad_version": "10.0.8",
        "violations": [
            {
                "type": "thermal_relief_connection",
                "severity": "error",
                "description": f"Thermal relief connection to zone incomplete (1 spoke) in {leak_path}",
                "items": [
                    {
                        "description": "Pad 4 [GND] of U1 on In1.Cu",
                        "pos": {"x": 14.0, "y": 12.0},
                        "uuid": "pad-u1-4",
                    },
                    {
                        "description": "Zone [GND] on In1.Cu",
                        "pos": {"x": 14.0, "y": 12.0},
                        "uuid": "z-gnd-in1",
                    },
                ],
            },
            {
                "type": "clearance",
                "severity": "error",
                "description": "Clearance violation (netclass 'Default' clearance 0.2000 mm; actual 0.0800 mm)",
                "items": [
                    {
                        "description": "Track [SIG_A] on F.Cu",
                        "pos": {"x": 25.8, "y": 14.0},
                        "uuid": "seg-siga-2",
                    },
                    {
                        "description": "Track [SIG_B] on F.Cu",
                        "pos": {"x": 26.0, "y": 14.3},
                        "uuid": "seg-sigb-1",
                    },
                ],
            },
            {
                "type": "clearance",
                "severity": "error",
                "description": "Clearance violation (netclass 'Default' clearance 0.2000 mm; actual 0.1700 mm)",
                "items": [
                    {
                        "description": "Track [SIG_A] on F.Cu",
                        "pos": {"x": 15.0, "y": 10.0},
                        "uuid": "seg-siga-1",
                    },
                ],
            },
            {
                "type": "via_dangling",
                "severity": "warning",
                "description": "Via is connected on only one layer",
                "items": [
                    {
                        "description": "Via [GND] on F.Cu - B.Cu",
                        "pos": {"x": 24.0, "y": 22.0},
                        "uuid": "via-gnd-1",
                    },
                ],
            },
            {
                "type": "silk_over_copper",
                "severity": "exclusion",
                "description": "Excluded silkscreen warning",
                "items": [],
            },
        ],
        "unconnected_items": [
            {
                "type": "unconnected_items",
                "severity": "error",
                "description": "Missing connection between items",
                "items": [
                    {
                        "description": "Pad 2 [SIG_B] of U1 on F.Cu",
                        "pos": {"x": 10.0, "y": 10.0},
                        "uuid": "pad-u1-2",
                    },
                    {
                        "description": "Pad 2 [SIG_B] of U2 on F.Cu",
                        "pos": {"x": 26.0, "y": 16.0},
                        "uuid": "pad-u2-2",
                    },
                ],
            },
        ],
    }


class VisualReportUnitTests(unittest.TestCase):
    def test_synthetic_4layer_all_three_panels_determinism_and_no_path_leaks(self):
        with tempfile.TemporaryDirectory(prefix="hr_vis_unit_") as d:
            before_pcb = os.path.join(d, "synth4_before.kicad_pcb")
            after_pcb = os.path.join(d, "synth4_after.kicad_pcb")
            drc_path = os.path.join(d, "drc.json")
            before_drc_path = os.path.join(d, "drc_before.json")
            route_path = os.path.join(d, "route.json")
            out1 = os.path.join(d, "report1.html")
            out2 = os.path.join(d, "report2.html")
            sum1 = os.path.join(d, "summary1.json")
            sum2 = os.path.join(d, "summary2.json")

            with open(before_pcb, "w", encoding="utf-8") as f:
                f.write(_make_synthetic_4layer_pcb(routed=False, include_split_zones=False))
            with open(after_pcb, "w", encoding="utf-8") as f:
                f.write(_make_synthetic_4layer_pcb(routed=True, include_split_zones=True))

            drc_data = _make_synthetic_drc(leak_path=after_pcb)
            with open(drc_path, "w", encoding="utf-8") as f:
                json.dump(drc_data, f)
            with open(before_drc_path, "w", encoding="utf-8") as f:
                json.dump({
                    "coordinate_units": "mm",
                    "violations": [],
                    "unconnected_items": drc_data["unconnected_items"] + [
                        {
                            "type": "unconnected_items",
                            "severity": "error",
                            "description": "Missing connection",
                            "items": [
                                {"description": "Pad 1 [SIG_A] of U1 on F.Cu", "pos": {"x": 10.0, "y": 14.0}},
                                {"description": "Pad 1 [SIG_A] of U2 on F.Cu", "pos": {"x": 26.0, "y": 14.0}},
                            ],
                        }
                    ],
                }, f)
            with open(route_path, "w", encoding="utf-8") as f:
                json.dump({
                    "connections": 10,
                    "connections_routed": 9,
                    "nets_to_route": 5,
                    "nets_complete": 4,
                    "vias": 3,
                    "off_board_pads": [
                        {"pad": "U2-1", "net": "SIG_A", "x_mm": 26.0, "y_mm": 14.0, "why": "touches edge"},
                    ],
                    "unrouted_details": [
                        {
                            "net": "SIG_B",
                            "missing": 1,
                            "reasons": ["blocked"],
                            "explain": [{"pad": "U2-2", "x_mm": 26.0, "y_mm": -16.0}],
                        },
                    ],
                }, f)

            argv_base = [
                "--pcb", after_pcb,
                "--before", before_pcb,
                "--drc-json", drc_path,
                "--before-drc-json", before_drc_path,
                "--route-json", route_path,
                "--max-drill-mm", "6.3",
                "--max-cards", "6",
                "--title", "Synthetic 4-Layer Audit",
            ]
            buf = io.StringIO()
            with mock.patch("sys.stdout", buf):
                rc1 = vr.main(argv_base + ["--out", out1, "--json-summary", sum1])
                rc2 = vr.main(argv_base + ["--out", out2, "--json-summary", sum2])
            self.assertEqual(rc1, 0)
            self.assertEqual(rc2, 0)

            with open(out1, "rb") as f1, open(out2, "rb") as f2:
                b1, b2 = f1.read(), f2.read()
            self.assertEqual(b1, b2, "Repeated runs must produce byte-identical HTML")
            with open(sum1, "rb") as f1, open(sum2, "rb") as f2:
                self.assertEqual(f1.read(), f2.read(), "Repeated runs must produce byte-identical summary JSON")

            html_text = b1.decode("utf-8")
            with open(sum1, encoding="utf-8") as f:
                summary = json.load(f)

            # Verify valid XML on every inline <svg>
            svgs, roots = _extract_svgs(html_text)
            self.assertGreaterEqual(len(svgs), 4 + 6 + 2)
            self.assertEqual(len(roots), len(svgs))

            # Verify physical top-to-bottom 4-layer order (In1.Cu & In2.Cu before B.Cu despite KiCad 10 ordinal 2!)
            self.assertEqual(summary["copper_layers"], ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"])

            # Verify selective power-rail coloring vs muted grey (#c8ccd0) for non-power nets
            rail_names = [r["net"] for r in summary["highlighted_rails"]]
            self.assertEqual(rail_names[0], "GND")
            self.assertIn("+3V3", rail_names)
            self.assertIn("+1V2", rail_names)
            self.assertNotIn("SIG_A", rail_names)
            self.assertNotIn("SIG_B", rail_names)
            self.assertIn(vr.MUTED_COPPER, html_text)

            # Verify Panel 2 worst-first finding classes, ordering, and red highlight rings
            card_classes = [c["class"] for c in summary["finding_cards"]]
            self.assertIn("max-drill", card_classes)
            self.assertIn("starved-thermal", card_classes)
            self.assertIn("clearance", card_classes)
            self.assertIn("unconnected", card_classes)
            # Worst-first: blocking max-drill must appear before clearance & warning
            self.assertLess(card_classes.index("max-drill"), card_classes.index("clearance"))
            # Clearance had 2 instances -> worst (actual 0.08 mm) picked with class_count == 2
            clr_card = next(c for c in summary["finding_cards"] if c["class"] == "clearance")
            self.assertEqual(clr_card["class_count"], 2)
            self.assertIn("0.0800", clr_card["description"])
            # Max-drill caught 9.4 mm drill on H1-1
            md_card = next(c for c in summary["finding_cards"] if c["class"] == "max-drill")
            self.assertEqual(md_card["severity"], "blocking")
            self.assertIn("9.4", md_card["description"])
            self.assertIn("H1-1", md_card["pads"])
            # Every finding card renders a red highlight ring
            self.assertEqual(html_text.count('data-highlight-ring="true"'), len(summary["finding_cards"]))
            self.assertIn(f'stroke="{vr.RING_RED}"', html_text)

            # Verify Panel 3 side-by-side Before / After pairs have IDENTICAL viewBox & data-mm-bounds!
            self.assertIn("id=\"panel-diff\"", html_text)
            diff_pairs = re.findall(r'<div class="diff-pair"[^>]*>.*?</div>\s*</div>\s*</div>', html_text, flags=re.S)
            self.assertGreaterEqual(len(summary["diff"]["items"]), 1)
            # Check paired SVGs inside panel-diff section
            panel3_slice = html_text.split('id="panel-diff"', 1)[1]
            p3_svgs, p3_roots = _extract_svgs(panel3_slice)
            self.assertEqual(len(p3_svgs), 2 * len(summary["diff"]["items"]))
            for i in range(0, len(p3_roots), 2):
                self.assertEqual(p3_roots[i].attrib["viewBox"], p3_roots[i + 1].attrib["viewBox"])
                self.assertEqual(p3_roots[i].attrib["data-mm-bounds"], p3_roots[i + 1].attrib["data-mm-bounds"])

            # Verify ZERO local filesystem absolute paths leaked into HTML or JSON summary
            norm_d = d.replace("\\", "/")
            for blob_name, blob in (("HTML", html_text), ("JSON", json.dumps(summary))):
                self.assertNotIn(d, blob, f"tempdir path leaked in {blob_name}")
                self.assertNotIn(norm_d, blob, f"normalized tempdir path leaked in {blob_name}")
                self.assertNotRegex(blob, r"(?<![A-Za-z0-9_])[A-Za-z]:[/\\]", f"Windows drive path leaked in {blob_name}")
                self.assertNotIn("/tmp/", blob, f"/tmp/ path leaked in {blob_name}")
                self.assertNotIn("secret_user", blob, f"DRC source path leaked in {blob_name}")

            # Verify SHA-256 matches actual output file
            self.assertEqual(summary["html_sha256"], hashlib.sha256(b1).hexdigest())

    def test_kicad10_inline_nets_explicit_highlights_and_diff_nets(self):
        with tempfile.TemporaryDirectory(prefix="hr_vis_k10_") as d:
            pcb = os.path.join(d, "k10_inline.kicad_pcb")
            out = os.path.join(d, "out.html")
            sum_path = os.path.join(d, "sum.json")
            with open(pcb, "w", encoding="utf-8") as f:
                f.write(_make_synthetic_4layer_pcb(inline_kicad10_nets=True, include_oversized_drill=False))

            summary = vr.generate_visual_report(
                pcb, out,
                before_path=pcb,
                highlight_nets=["+3V3", "GND"],
                diff_nets=["+3V3"],
                json_summary_path=sum_path,
            )
            self.assertEqual([r["net"] for r in summary["highlighted_rails"]], ["+3V3", "GND"])
            self.assertEqual(summary["findings_total"], 0)
            self.assertEqual(len(summary["diff"]["items"]), 1)
            self.assertEqual(summary["diff"]["items"][0]["net"], "+3V3")
            with open(out, encoding="utf-8") as f:
                html_text = f.read()
            self.assertIn('data-zero-findings="true"', html_text)
            _extract_svgs(html_text)

    def test_diff_mode_identical_boards_without_explicit_diff_nets(self):
        with tempfile.TemporaryDirectory(prefix="hr_vis_nodiff_") as d:
            pcb = os.path.join(d, "same.kicad_pcb")
            out = os.path.join(d, "out.html")
            with open(pcb, "w", encoding="utf-8") as f:
                f.write(_make_synthetic_4layer_pcb(include_oversized_drill=False))
            summary = vr.generate_visual_report(pcb, out, before_path=pcb)
            self.assertEqual(summary["diff"]["items"], [])
            with open(out, encoding="utf-8") as f:
                self.assertIn('data-no-copper-diff="true"', f.read())

    def test_legacy_edge_shapes_signal_only_fallback_and_via_drill_check(self):
        # Covers gr_rect, gr_poly with inline arc, gr_circle, legacy gr_arc (angle), legacy (module ...),
        # fp_text reference/value, fp_line Edge.Cuts, signal-only rail fallback, and oversized via drill.
        pcb_text = """(kicad_pcb
            (version 20211014)
            (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
            (net 0 "") (net 1 "DATA_0") (net 2 "DATA_1")
            (gr_rect (start 0 0) (end 30 20) (layer "Edge.Cuts"))
            (gr_circle (center 5 5) (end 6 5) (layer "Edge.Cuts"))
            (gr_poly (pts (xy 10 2) (arc (start 10 2) (mid 12 3) (end 14 2)) (xy 12 0.5)) (layer "Edge.Cuts"))
            (gr_arc (start 20 10) (end 22 10) (angle 90) (layer "Edge.Cuts"))
            (module "Legacy:R"
                (layer "F.Cu")
                (at 15 10 0)
                (fp_text reference "R1" (at 0 -1))
                (fp_text value "10k" (at 0 1))
                (fp_line (start -1 -1) (end 1 -1) (layer "Edge.Cuts"))
                (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "DATA_0"))
                (pad "2" smd circle (at 1 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "DATA_1"))
            )
            (via (at 20 15) (size 8.0) (drill 7.0) (layers "F.Cu" "B.Cu") (net 1))
            (zone (net 1) (layer "F.Cu") (polygon (pts (xy 1 1) (xy 5 1) (xy 5 5) (xy 1 5))))
        )"""
        board = vr.parse_kicad_pcb(pcb_text, board_name="legacy_board")
        self.assertEqual(board.copper_layers, ["F.Cu", "B.Cu"])
        self.assertEqual(len(board.outline_circles), 1)
        self.assertGreaterEqual(len(board.outline_paths), 4)
        self.assertEqual(board.footprints[0].ref, "R1")
        rails = vr.detect_power_rails(board)
        self.assertIn("DATA_0", rails)
        drill_findings = vr.check_max_drill(board, 6.3)
        self.assertEqual(len(drill_findings), 1)
        self.assertIn("Via drill", drill_findings[0].description)
        html_doc = vr.build_report_html(board, findings=drill_findings, all_findings_count=1)
        _extract_svgs(html_doc)

    def test_board_without_edge_cuts_fallback_bbox(self):
        pcb_text = """(kicad_pcb
            (version 20240108)
            (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
            (net 0 "") (net 1 "GND") (net 2 "+5V")
            (footprint "Test:P" (layer "F.Cu") (at 10 10 0)
                (property "Reference" "C1")
                (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "GND"))
            )
            (segment (start 10 10) (end 20 10) (width 0.3) (layer "F.Cu") (net 1))
            (arc (start 20 10) (mid 22 12) (end 24 10) (width 0.3) (layer "F.Cu") (net 2))
            (via (at 24 10) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))
            (zone (net 1) (net_name "GND") (layer "B.Cu")
                (polygon (pts (xy 5 5) (xy 25 5) (xy 25 20) (xy 5 20)))
                (filled_polygon (layer "B.Cu") (pts (xy 6 6) (xy 24 6) (xy 24 19) (xy 6 19)))
            )
        )"""
        board = vr.parse_kicad_pcb(pcb_text, board_name="no_outline")
        self.assertFalse(board.is_empty)
        self.assertLessEqual(board.bbox[0], 6.0)
        self.assertGreaterEqual(board.bbox[2], 24.0)
        html_doc = vr.build_report_html(board)
        _extract_svgs(html_doc)

    def test_empty_board_and_drc_classification_variants(self):
        empty_pcb = '(kicad_pcb (version 20240108) (layers (0 "F.Cu" signal) (31 "B.Cu" signal)))'
        board = vr.parse_kicad_pcb(empty_pcb, board_name="empty_test")
        self.assertTrue(board.is_empty)
        html_doc = vr.build_report_html(board)
        self.assertIn("Empty board", html_doc)
        _extract_svgs(html_doc)

        # Verify DRC classification helpers & mil coordinate scaling
        drc = {
            "coordinate_units": "mil",
            "violations": [
                {"type": "shorting_items", "severity": "error", "description": "Short", "items": [{"description": "Pad 1 [A&B] of J1 on F.Cu", "pos": {"x": 1000, "y": 500}}]},
                {"type": "copper_edge_clearance", "severity": "error", "description": "Edge", "items": []},
                {"type": "hole_clearance", "severity": "error", "description": "Hole", "items": [{"pos": {"x": 200, "y": 300}}]},
                {"type": "drill_out_of_range", "severity": "error", "description": "Drill", "items": []},
                {"type": "via_annular_width", "severity": "warning", "description": "Annular", "items": []},
                {"type": "custom_mystery_rule", "severity": "info", "description": "Info", "items": []},
            ],
            "unconnected_items": [],
        }
        findings = vr.parse_drc_findings(drc, board)
        classes = {f.finding_class for f in findings}
        self.assertEqual(
            classes,
            {"shorting-items", "copper-edge-clearance", "hole-clearance", "max-drill", "annular-width", "custom-mystery-rule"},
        )
        short_f = next(f for f in findings if f.finding_class == "shorting-items")
        self.assertAlmostEqual(short_f.x, 25.4, places=2)
        self.assertIn("A&B", short_f.nets)
        # Ensure XML escaping of `&` in net names stays valid SVG XML!
        html_escaped = vr.build_report_html(board, findings=vr.select_worst_findings(findings, max_cards=6), all_findings_count=len(findings))
        _extract_svgs(html_escaped)

    def test_error_handling_clean_exit_codes(self):
        with tempfile.TemporaryDirectory(prefix="hr_vis_err_") as d:
            good_pcb = os.path.join(d, "good.kicad_pcb")
            with open(good_pcb, "w", encoding="utf-8") as f:
                f.write(_make_synthetic_4layer_pcb(include_oversized_drill=False))
            out = os.path.join(d, "out.html")

            # 1. Missing PCB file
            err = io.StringIO()
            with mock.patch("sys.stderr", err):
                rc = vr.main(["--pcb", os.path.join(d, "nope.kicad_pcb"), "--out", out])
            self.assertEqual(rc, 2)
            self.assertIn("not found", err.getvalue())

            # 2. Malformed S-expression
            bad_sexpr = os.path.join(d, "bad.kicad_pcb")
            with open(bad_sexpr, "w", encoding="utf-8") as f:
                f.write("(kicad_pcb (unclosed")
            err = io.StringIO()
            with mock.patch("sys.stderr", err):
                rc = vr.main(["--pcb", bad_sexpr, "--out", out])
            self.assertEqual(rc, 2)
            self.assertIn("unclosed", err.getvalue())

            # 3. Unexpected ')'
            with self.assertRaises(vr.VisualReportError):
                vr.parse_sexpr("(a))")

            # 4. Non-kicad_pcb file
            not_pcb = os.path.join(d, "not_pcb.kicad_pcb")
            with open(not_pcb, "w", encoding="utf-8") as f:
                f.write("(something_else 1 2 3)")
            with self.assertRaises(vr.VisualReportError):
                vr.parse_kicad_pcb_file(not_pcb)

            # 5. Malformed DRC JSON & wrong schema
            bad_drc = os.path.join(d, "bad.json")
            with open(bad_drc, "w", encoding="utf-8") as f:
                f.write("{not json")
            err = io.StringIO()
            with mock.patch("sys.stderr", err):
                rc = vr.main(["--pcb", good_pcb, "--out", out, "--drc-json", bad_drc])
            self.assertEqual(rc, 2)
            self.assertIn("malformed DRC JSON", err.getvalue())

            wrong_drc = os.path.join(d, "wrong.json")
            with open(wrong_drc, "w", encoding="utf-8") as f:
                json.dump({"foo": "bar"}, f)
            with self.assertRaises(vr.VisualReportError):
                vr.load_drc_json_file(wrong_drc)

            # 6. Missing DRC JSON & missing route JSON
            with self.assertRaises(vr.VisualReportError):
                vr.load_drc_json_file(os.path.join(d, "missing_drc.json"))
            with self.assertRaises(vr.VisualReportError):
                vr.load_route_json_findings(os.path.join(d, "missing_route.json"), vr.parse_kicad_pcb_file(good_pcb))

            # 7. Missing kicad-cli on --run-drc
            err = io.StringIO()
            with mock.patch.object(vr, "_find_kicad_cli", return_value=None), mock.patch("sys.stderr", err):
                rc = vr.main(["--pcb", good_pcb, "--out", out, "--run-drc"])
            self.assertEqual(rc, 2)
            self.assertIn("kicad-cli not found", err.getvalue())


class VisualReportLiveKiCadTests(unittest.TestCase):
    def _find_demo_board(self):
        cands = [
            r"C:\Program Files\KiCad\10.0\share\kicad\demos\stickhub\StickHub.kicad_pcb",
            r"C:\Program Files\KiCad\10.0\share\kicad\demos\kit-dev-coldfire-xilinx_5213\kit-dev-coldfire-xilinx_5213.kicad_pcb",
            "/usr/share/kicad/demos/stickhub/StickHub.kicad_pcb",
            "/usr/share/kicad/demos/kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213.kicad_pcb",
        ]
        return next((p for p in cands if os.path.isfile(p)), None)

    def test_live_kicad_cli_demo_run_drc_deterministic_and_zero_path_leaks(self):
        cli = vr._find_kicad_cli()
        if not cli:
            self.skipTest("kicad-cli not available")
        demo = self._find_demo_board()
        if not demo:
            self.skipTest("KiCad demo board (StickHub / coldfire) not installed")

        with tempfile.TemporaryDirectory(prefix="hr_vis_live_") as d:
            out1 = os.path.join(d, "live1.html")
            out2 = os.path.join(d, "live2.html")
            sum1 = os.path.join(d, "live1.json")
            cmd_base = [
                sys.executable,
                os.path.join(TOOLS, "visual_report.py"),
                "--pcb", demo,
                "--run-drc",
                "--max-drill-mm", "6.3",
            ]
            if os.name == "nt" and os.path.isfile(HIDDEN):
                cmd_base = [sys.executable, HIDDEN] + cmd_base

            p1 = subprocess.run(cmd_base + ["--out", out1, "--json-summary", sum1], capture_output=True, text=True, check=False)
            self.assertEqual(p1.returncode, 0, f"run 1 failed:\n{p1.stdout}\n{p1.stderr}")
            p2 = subprocess.run(cmd_base + ["--out", out2], capture_output=True, text=True, check=False)
            self.assertEqual(p2.returncode, 0, f"run 2 failed:\n{p2.stdout}\n{p2.stderr}")

            with open(out1, "rb") as f1, open(out2, "rb") as f2:
                b1, b2 = f1.read(), f2.read()
            self.assertEqual(b1, b2, "Live KiCad --run-drc report must be byte-identical across runs")

            html_text = b1.decode("utf-8")
            with open(sum1, encoding="utf-8") as f:
                summary = json.load(f)

            svgs, _ = _extract_svgs(html_text)
            self.assertGreaterEqual(len(svgs), len(summary["copper_layers"]))
            self.assertGreater(summary["counts"]["pads"], 10)
            self.assertGreater(summary["counts"]["segments"], 10)
            self.assertTrue(any(r["net"] == "GND" for r in summary["highlighted_rails"]))

            # Zero local filesystem paths leaked
            demo_dir = os.path.dirname(demo)
            for blob in (html_text, json.dumps(summary)):
                self.assertNotIn(d, blob)
                self.assertNotIn(d.replace("\\", "/"), blob)
                self.assertNotIn(demo_dir, blob)
                self.assertNotIn(demo_dir.replace("\\", "/"), blob)
                self.assertNotRegex(blob, r"(?<![A-Za-z0-9_])[A-Za-z]:[/\\]")

    def test_live_kicad_cli_inprocess_with_real_drc_findings(self):
        cli = vr._find_kicad_cli()
        if not cli:
            self.skipTest("kicad-cli not available")
        cands = [
            r"C:\Program Files\KiCad\10.0\share\kicad\demos\multichannel\multichannel_mixer-unrouted.kicad_pcb",
            r"C:\Program Files\KiCad\10.0\share\kicad\demos\stickhub\StickHub.kicad_pcb",
            "/usr/share/kicad/demos/multichannel/multichannel_mixer-unrouted.kicad_pcb",
            "/usr/share/kicad/demos/stickhub/StickHub.kicad_pcb",
        ]
        demo = next((p for p in cands if os.path.isfile(p)), None)
        if not demo:
            self.skipTest("KiCad demo board not installed")

        with tempfile.TemporaryDirectory(prefix="hr_vis_live_inp_") as d:
            out_html = os.path.join(d, "live_inproc.html")
            out_json = os.path.join(d, "live_inproc.json")
            buf = io.StringIO()
            with mock.patch("sys.stdout", buf):
                rc = vr.main(["--pcb", demo, "--out", out_html, "--run-drc", "--json-summary", out_json])
            self.assertEqual(rc, 0)
            with open(out_html, encoding="utf-8") as f:
                html_text = f.read()
            with open(out_json, encoding="utf-8") as f:
                summary = json.load(f)
            _extract_svgs(html_text)
            self.assertNotIn(d, html_text)
            self.assertNotRegex(html_text, r"(?<![A-Za-z0-9_])[A-Za-z]:[/\\]")
            if "unrouted" in os.path.basename(demo):
                self.assertGreater(summary["findings_total"], 0)
                self.assertGreater(len(summary["finding_cards"]), 0)
                self.assertIn('data-highlight-ring="true"', html_text)


if __name__ == "__main__":
    unittest.main()
