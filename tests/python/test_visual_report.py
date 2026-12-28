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


def _comparison_board():
    return """(kicad_pcb (version 20260101)
      (layers (0 "F.Cu" signal) (2 "In1.Cu" signal) (31 "B.Cu" signal))
      (setup (stackup (layer "dielectric 1" (thickness 0.21))) (pad_to_mask_clearance 0.05))
      (net 1 "A") (net 2 "GND")
      (gr_poly (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20)) (layer "Edge.Cuts"))
      (footprint "Lib:X" (layer "F.Cu") (at 4 4) (property "Reference" "U1")
        (uuid "00000000-0000-4000-8000-000000000001")
        (fp_circle (center 0 0) (end 0 1) (layer "Edge.Cuts"))
        (pad "1" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net 1 "A")
          (uuid "00000000-0000-4000-8000-000000000002")))
      (segment (start 1 1) (end 5 1) (width 0.2) (layer "F.Cu") (net 1))
      (via (at 5 1) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
      (arc (start 1 5) (mid 2 6) (end 3 5) (width 0.1) (layer "B.Cu") (net 1))
      (zone (net 2) (net_name "GND") (layers "F.Cu" "B.Cu")
        (connect_pads (clearance 0.3))
        (polygon (pts (xy 8 8) (xy 18 8) (xy 18 18) (xy 8 18)))
        (filled_polygon (layer "B.Cu") (pts (xy 9 9) (xy 17 9) (xy 17 17) (xy 9 17)))
        (uuid "00000000-0000-4000-8000-000000000003")))"""


class BoardComparisonTests(unittest.TestCase):
    def test_one_change_boards(self):
        base = _comparison_board()
        track = '(segment (start 1 1) (end 5 1) (width 0.2) (layer "F.Cu") (net 1))'
        split = track.replace("end 5", "end 3") + track.replace("start 1", "start 3")
        # In review order. Item 322 joins the divided track and reports the track count separately.
        cases = [
            (track, split, {}, []),
            ("(start 1 1) (end 5 1)", "(start 5 1) (end 1 1)", {}, []),
            ("width 0.2", "width 0.200001", {"A": ["segments"]}, []),
            ("at 5 1", "at 5.1 1", {"A": ["vias"]}, []),
            ('layers "F.Cu" "B.Cu") (net 1', 'layers "F.Cu" "In1.Cu") (net 1', {"A": ["vias"]}, []),
            ("mid 2 6", "mid 2 6.000001", {"A": ["arcs"]}, []),
            ("(xy 17 9)", "(xy 16 9) (xy 17 10)", {"GND": ["zone fills"]}, []),
            ("xy 18 18", "xy 18 17.999999", {"GND": ["zone outlines"]}, []),
            ("clearance 0.3", "clearance 0.31", {}, ["zone"]),
            ('(net 1 "A")\n          (uuid', '(net 2 "GND")\n          (uuid',
             {"A": ["pad nets"], "GND": ["pad nets"]}, []),
            ("size 1 1", "size 1 1.1", {}, ["pad"]),
            ("at 2 0", "at 2.1 0", {}, ["pad"]),
            ("(setup", '(gr_line (start 1 2) (end 3 2) (layer "F.Cu")) (setup', {}, ["gr_line"]),
            ("end 0 1", "end 0 1.1", {}, ["footprint"]),
            ("xy 20 20", "xy 19 20", {}, ["gr_poly"]),
            ("thickness 0.21", "thickness 0.22", {}, ["setup"]),
            ("clearance 0.05", "clearance 0.06", {}, ["setup"]),
            ("at 4 4", "at 5 4", {}, ["footprint"]),
            ("00000000-", "11111111-", {}, []),
            ("(start 1 5) (mid 2 6) (end 3 5)", "(start 3 5) (mid 2 6) (end 1 5)", {}, []),
        ]
        with tempfile.TemporaryDirectory() as folder:
            before, after, out, summary = [os.path.join(folder, name) for name in
                                           ("before.kicad_pcb", "after.kicad_pcb", "out.html", "out.json")]
            with open(before, "w", encoding="utf-8") as f:
                f.write(base)
            for old, new, nets, other in cases:
                with self.subTest(change=new):
                    self.assertIn(old, base)
                    with open(after, "w", encoding="utf-8") as f:
                        f.write(base.replace(old, new))
                    def report():
                        vr.generate_visual_report(after, out, before_path=before, json_summary_path=summary)
                        with open(out, "rb") as h, open(summary, "rb") as j:
                            return h.read(), j.read()
                    page, data = report()
                    self.assertEqual((page, data), report())
                    totals = json.loads(data)["diff"]["totals"]
                    self.assertEqual(totals["net_changes"], nets)
                    self.assertEqual(totals["changed_nets"], len(nets))
                    self.assertEqual(totals["other_board_data"], other)
                    html = page.decode()
                    self.assertIn(totals["scope"], html)
                    self.assertIn("integer nanometres", totals["scope"])
                    self.assertEqual("other board data differs" in html, bool(other))
                    self.assertEqual('data-no-copper-diff="true"' in html, not (nets or other))
                    panel = html.split('id="panel-diff"', 1)[1]
                    for kind in other + [k for kinds in nets.values() for k in kinds]:
                        self.assertIn(kind, panel)
                    _extract_svgs(html)

    def test_compare_every_record_even_without_crops(self):
        base = _comparison_board()
        extra = '(polygon (pts (xy 10 10) (xy 11 10) (xy 11 11)))'
        base = base.replace("(filled_polygon", extra + "(filled_polygon")
        after = base.replace("xy 11 11", "xy 11 11.000001").replace("xy 17 17", "xy 17 16.999999")
        after = after.replace("at 5 1", "at 5.000001 1")
        items, totals = vr.compute_board_diff(vr.parse_kicad_pcb(base), vr.parse_kicad_pcb(after),
                                             diff_nets=["A"], max_diffs=0)
        self.assertEqual(items, [])
        self.assertEqual(totals["net_changes"], {"A": ["vias"], "GND": ["zone fills", "zone outlines"]})

    def test_netless_copper_duplicate_pads_nested_uuids_and_drc_deltas(self):
        base = _comparison_board().replace(
            '(pad "1" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net 1 "A")',
            '(path "/00000000-0000-4000-8000-000000000004") '
            '(tstamps "00000000-0000-4000-8000-000000000005") '
            '(pad "1" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net 1 "A")',
        )
        base = base[:-1] + (
            ' (group "G1" (uuid "00000000-0000-4000-8000-000000000006") '
            '(members "00000000-0000-4000-8000-000000000001"))'
            ' (segment (start 0 2) (end 1 2) (width 0.2) (layer "F.Cu") (net 0)))'
        )
        # Replacing UUIDs in path, tstamps and group members causes no change.
        re_uuid = base.replace("00000000-", "22222222-")
        _, totals = vr.compute_board_diff(vr.parse_kicad_pcb(base), vr.parse_kicad_pcb(re_uuid))
        self.assertEqual(totals["net_changes"], {})
        self.assertEqual(totals["other_board_data"], [])

        # Moving netless copper reports the record kind in other_board_data.
        moved_netless = base.replace("(start 0 2) (end 1 2)", "(start 0 2) (end 2 2)")
        _, totals = vr.compute_board_diff(vr.parse_kicad_pcb(base), vr.parse_kicad_pcb(moved_netless))
        self.assertEqual(totals["net_changes"], {})
        self.assertEqual(totals["other_board_data"], ["segment"])

        # Duplicate pad numbers distinguish exchanged nets by pad position.
        dup_before = base.replace(
            '(uuid "00000000-0000-4000-8000-000000000002")))',
            '(uuid "00000000-0000-4000-8000-000000000002")) '
            '(pad "1" smd rect (at 4 0) (size 1 1) (layers "F.Cu") (net 2 "GND")))',
        )
        dup_after = dup_before.replace('(at 2 0) (size 1 1) (layers "F.Cu") (net 1 "A")',
                                       '(at 2 0) (size 1 1) (layers "F.Cu") (net 2 "GND")').replace(
            '(at 4 0) (size 1 1) (layers "F.Cu") (net 2 "GND")',
            '(at 4 0) (size 1 1) (layers "F.Cu") (net 1 "A")',
        )
        _, totals = vr.compute_board_diff(vr.parse_kicad_pcb(dup_before), vr.parse_kicad_pcb(dup_after))
        self.assertEqual(totals["net_changes"], {"A": ["pad nets"], "GND": ["pad nets"]})
        self.assertEqual(totals["other_board_data"], [])

        # Two DRC files with different counts for net A report a DRC count change.
        b = vr.parse_kicad_pcb(base)
        before_drc = {"violations": [], "unconnected_items": []}
        after_drc = {
            "violations": [{
                "type": "clearance",
                "severity": "error",
                "description": "Clearance violation",
                "items": [{"pos": {"x": 1.0, "y": 1.0}, "description": "Track [A] on F.Cu"}],
            }],
            "unconnected_items": [],
        }
        _, totals = vr.compute_board_diff(b, b, before_drc=before_drc, after_drc=after_drc)
        self.assertEqual(totals["net_changes"], {"A": ["DRC counts"]})
        self.assertEqual(totals["other_board_data"], [])

    def test_divided_tracks_join_and_strict_limits(self):
        base = _comparison_board()
        track = '(segment (start 1 1) (end 5 1) (width 0.2) (layer "F.Cu") (net 1))'

        def seg(x1, y1, x2, y2, w="0.2", layer="F.Cu", net=1, extra=""):
            return f'(segment (start {x1} {y1}) (end {x2} {y2}) (width {w}) (layer "{layer}") (net {net}){extra})'

        # 1. Divided in two and in three, with overlaps, duplicates, reversed ends and a via at the joint.
        same_copper_cases = [
            ("split_two", seg(1, 1, 3, 1) + seg(3, 1, 5, 1), 1),
            ("split_two_reversed", seg(5, 1, 3, 1) + seg(3, 1, 1, 1), 1),
            ("split_three", seg(4, 1, 5, 1) + seg(1, 1, 2, 1) + seg(2, 1, 4, 1), 2),
            ("overlap_two", seg(1, 1, 4, 1) + seg(2, 1, 5, 1), 1),
            ("overlap_three", seg(1, 1, 3.5, 1) + seg(2, 1, 4.5, 1) + seg(3, 1, 5, 1), 2),
            ("contained_overlap", seg(1, 1, 5, 1) + seg(2, 1, 4, 1), 1),
            ("duplicate", seg(1, 1, 5, 1) + seg(1, 1, 5, 1), 1),
            ("duplicate_reversed", seg(1, 1, 5, 1) + seg(5, 1, 1, 1), 1),
            ("zero_length_on_track", seg(1, 1, 5, 1) + seg(3, 1, 3, 1), 1),
        ]
        via_joint = '(via (at 3 1) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))'
        for with_via in (False, True):
            b_src = base.replace(track, track + via_joint) if with_via else base
            b_before = vr.parse_kicad_pcb(b_src)
            for label, repl, delta in same_copper_cases:
                with self.subTest(case=label, via_at_joint=with_via):
                    a_src = b_src.replace(track, repl)
                    b_after = vr.parse_kicad_pcb(a_src)
                    _, totals = vr.compute_board_diff(b_before, b_after)
                    self.assertEqual(totals["net_changes"], {})
                    self.assertEqual(totals["changed_nets"], 0)
                    self.assertEqual(totals["other_board_data"], [])
                    self.assertEqual(totals["track_count_before"], 1)
                    self.assertEqual(totals["track_count_after"], 1 + delta)
                    self.assertEqual(totals["track_count_delta"], delta)
                    self.assertEqual(totals["track_count_changes"], {"A": {"before": 1, "after": 1 + delta, "delta": delta}})

        # Moving the via at the joint must still report a via change.
        b_via = vr.parse_kicad_pcb(base.replace(track, track + via_joint))
        a_via = vr.parse_kicad_pcb(base.replace(track, seg(1, 1, 3, 1) + seg(3, 1, 5, 1) + via_joint.replace("at 3 1", "at 3.000001 1")))
        _, totals = vr.compute_board_diff(b_via, a_via)
        self.assertEqual(totals["net_changes"], {"A": ["vias"]})

        # Vertical and negative-slope diagonal tracks divided at exact integer points.
        for label, orig, parts in [
            ("vertical", seg(2, 1, 2, 7), seg(2, 1, 2, 3) + seg(2, 3, 2, 5) + seg(2, 5, 2, 7)),
            ("diag_pos", seg(1, 1, 4, 7), seg(1, 1, 2, 3) + seg(2, 3, 4, 7)),
            ("diag_neg", seg(1, 7, 4, 1), seg(1, 7, 2, 5) + seg(2, 5, 4, 1)),
        ]:
            with self.subTest(axis=label):
                _, totals = vr.compute_board_diff(
                    vr.parse_kicad_pcb(base.replace(track, orig)),
                    vr.parse_kicad_pcb(base.replace(track, parts)),
                )
                self.assertEqual(totals["net_changes"], {})
                self.assertEqual(totals["other_board_data"], [])
                self.assertGreater(totals["track_count_delta"], 0)

        # Standalone zero-length segment deduplicates with a duplicate, and reports a 1 nm move.
        z_before = vr.parse_kicad_pcb(base.replace(track, seg(3, 2, 3, 2)))
        z_dup = vr.parse_kicad_pcb(base.replace(track, seg(3, 2, 3, 2) + seg(3, 2, 3, 2)))
        z_moved = vr.parse_kicad_pcb(base.replace(track, seg(3.000001, 2, 3.000001, 2)))
        _, z_tot = vr.compute_board_diff(z_before, z_dup)
        self.assertEqual(z_tot["net_changes"], {})
        self.assertEqual(z_tot["track_count_delta"], 1)
        _, z_mov_tot = vr.compute_board_diff(z_before, z_moved)
        self.assertEqual(z_mov_tot["net_changes"], {"A": ["segments"]})

        # Netless divided track joins without reporting other_board_data, while keeping track count delta.
        nl_base = base[:-1] + " " + seg(0, 2, 2, 2, net=0) + ")"
        nl_split = base[:-1] + " " + seg(0, 2, 1, 2, net=0) + seg(1, 2, 2, 2, net=0) + ")"
        _, nl_tot = vr.compute_board_diff(vr.parse_kicad_pcb(nl_base), vr.parse_kicad_pcb(nl_split))
        self.assertEqual(nl_tot["net_changes"], {})
        self.assertEqual(nl_tot["other_board_data"], [])
        self.assertEqual(nl_tot["track_count_delta"], 1)
        self.assertEqual(nl_tot["track_count_changes"], {})

        # Netless via still reports other_board_data when moved.
        nl_via_a = base[:-1] + ' (via (at 2 2) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 0)))'
        nl_via_b = base[:-1] + ' (via (at 3 2) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 0)))'
        _, nl_via_tot = vr.compute_board_diff(vr.parse_kicad_pcb(nl_via_a), vr.parse_kicad_pcb(nl_via_b))
        self.assertEqual(nl_via_tot["other_board_data"], ["via"])

        # 2. Strict zero-tolerance limits: 1 nm gap, different width, 1 nm off axis, layer, net, flags.
        must_report_cases = [
            ("gap_1nm_horiz", seg(1, 1, 3, 1) + seg(3.000001, 1, 5, 1), {"A": ["segments"]}),
            ("diff_width_1nm", seg(1, 1, 3, 1, w="0.2") + seg(3, 1, 5, 1, w="0.200001"), {"A": ["segments"]}),
            ("off_axis_1nm_parallel", seg(1, 1, 3, 1) + seg(3, 1.000001, 5, 1.000001), {"A": ["segments"]}),
            ("off_axis_1nm_kink", seg(1, 1, 3, 1.000001) + seg(3, 1.000001, 5, 1), {"A": ["segments"]}),
            ("off_axis_1nm_tilt", seg(1, 1, 3, 1) + seg(3, 1, 5, 1.000001), {"A": ["segments"]}),
            ("diff_layer", seg(1, 1, 3, 1, layer="F.Cu") + seg(3, 1, 5, 1, layer="B.Cu"), {"A": ["segments"]}),
            ("diff_net", seg(1, 1, 3, 1, net=1) + seg(3, 1, 5, 1, net=2), {"A": ["segments"], "GND": ["segments"]}),
            ("diff_locked", seg(1, 1, 3, 1, extra=" (locked)") + seg(3, 1, 5, 1), {"A": ["segments"]}),
        ]
        b_base = vr.parse_kicad_pcb(base)
        for label, repl, expected_nets in must_report_cases:
            with self.subTest(limit=label):
                _, totals = vr.compute_board_diff(b_base, vr.parse_kicad_pcb(base.replace(track, repl)))
                self.assertEqual(totals["net_changes"], expected_nets)
                self.assertEqual(totals["other_board_data"], [])

        # Diagonal track 1 nm off axis and vertical 1 nm gap must stay reported.
        _, diag_off = vr.compute_board_diff(
            vr.parse_kicad_pcb(base.replace(track, seg(1, 1, 5, 5))),
            vr.parse_kicad_pcb(base.replace(track, seg(1, 1, 3, 3.000001) + seg(3, 3.000001, 5, 5))),
        )
        self.assertEqual(diag_off["net_changes"], {"A": ["segments"]})
        _, vert_gap = vr.compute_board_diff(
            vr.parse_kicad_pcb(base.replace(track, seg(2, 1, 2, 5))),
            vr.parse_kicad_pcb(base.replace(track, seg(2, 1, 2, 3) + seg(2, 3.000001, 2, 5))),
        )
        self.assertEqual(vert_gap["net_changes"], {"A": ["segments"]})

        # Malformed segments fall back safely without joining or crashing.
        self.assertIsNone(vr._segment_geometry(("F.Cu", "B.Cu"), ()))
        self.assertIsNone(vr._segment_geometry(("F.Cu",), (("xy", "bad", 0), ("xy", 1, 0), ("width", 1), ("layer", "F.Cu"))))
        self.assertIsNone(vr._segment_geometry(("F.Cu",), (("xy", 0, 0), ("xy", 1, 0), ("xy", 2, 0), ("layer", "F.Cu"))))
        self.assertIsNone(vr._segment_geometry(("F.Cu",), (("xy", 0, 0), ("xy", 1, 0), ("width", 1), ("width", 2), ("layer", "F.Cu"))))
        self.assertIsNone(vr._segment_geometry(("F.Cu",), (("xy", 0, 0), ("xy", 1, 0), ("width", 1), ("layer", "F.Cu"), ("layer", "F.Cu"))))
        self.assertIsNone(vr._segment_geometry(("F.Cu",), (("xy", 0, 0), ("xy", 1, 0), ("width", 1), ("layer", "B.Cu"))))
        bad_seg_board = base.replace(track, '(segment (start 1 1) (end 5 1) (layer "F.Cu") (net 1))')
        _, bad_tot = vr.compute_board_diff(b_base, vr.parse_kicad_pcb(bad_seg_board))
        self.assertEqual(bad_tot["net_changes"], {"A": ["segments"]})

        # HTML report shows the separate track count fact (including > 8 nets summary).
        many_nets = "".join(f' (net {i} "N{i}")' for i in range(3, 13))
        many_segs_b = "".join(seg(1, i, 5, i, net=i) for i in range(3, 13))
        many_segs_a = "".join(seg(1, i, 3, i, net=i) + seg(3, i, 5, i, net=i) for i in range(3, 13))
        many_b = vr.parse_kicad_pcb(base.replace('(net 2 "GND")', '(net 2 "GND")' + many_nets).replace(track, many_segs_b))
        many_a = vr.parse_kicad_pcb(base.replace('(net 2 "GND")', '(net 2 "GND")' + many_nets).replace(track, many_segs_a))
        diff_items, diff_totals = vr.compute_board_diff(many_b, many_a)
        self.assertEqual(diff_totals["changed_nets"], 0)
        self.assertEqual(diff_totals["track_count_delta"], 10)
        html_doc = vr.build_report_html(many_a, before_board=many_b, diff_items=diff_items, diff_totals=diff_totals)
        self.assertIn('data-track-count-change="true"', html_doc)
        self.assertIn("and 2 more nets", html_doc)
        self.assertIn('data-no-copper-diff="true"', html_doc)
        _extract_svgs(html_doc)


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


class InteractiveDiffTests(unittest.TestCase):
    def test_pad_centres_rotate_with_the_footprint_but_angles_are_absolute(self):
        source = '''(kicad_pcb
          (footprint "Test:Socket" (layer "B.Cu") (at 24 10 90) (property "Reference" "J1")
            (pad "1" smd roundrect (at -1 0) (size 1.6 0.5) (layers "B.Cu") (roundrect_rratio 0.1))
            (pad "2" smd rect (at 1 0 90) (size 1.6 0.5) (layers "B.Cu"))))'''
        board = vr.parse_kicad_pcb(source)
        expected = [(24, 11, 0), (24, 9, 90)]
        self.assertEqual([(p.x, p.y, p.rot) for p in board.pads], expected)
        diff = vr.compute_interactive_diff(board, board)
        self.assertCountEqual([(p[0], p[1], p[4]) for p in diff["pads"]], expected)

    def test_default_diff_remains_zero_script_and_interactive_requires_before(self):
        with tempfile.TemporaryDirectory(prefix="hr_idiff_static_") as d:
            pcb = os.path.join(d, "b.kicad_pcb")
            out = os.path.join(d, "static.html")
            with open(pcb, "w", encoding="utf-8") as f:
                f.write(_comparison_board())
            vr.generate_visual_report(pcb, out, before_path=pcb)
            with open(out, encoding="utf-8") as f:
                static_html = f.read()
            self.assertNotIn("<script", static_html.lower())
            self.assertNotIn("panel-interactive-diff", static_html)
            for rule in ("prefers-color-scheme: light", "prefers-color-scheme: dark", "prefers-contrast: more",
                         "forced-colors: active", "prefers-reduced-motion: reduce", ":focus-visible"):
                self.assertIn(rule, static_html)

            err = io.StringIO()
            with mock.patch("sys.stderr", err):
                rc = vr.main(["--pcb", pcb, "--out", out, "--interactive-diff"])
            self.assertEqual(rc, 2)
            self.assertIn("--interactive-diff requires --before", err.getvalue())

    def test_interactive_diff_all_item321_single_change_boards_and_determinism(self):
        base = _comparison_board()
        track = '(segment (start 1 1) (end 5 1) (width 0.2) (layer "F.Cu") (net 1))'
        split = track.replace("end 5", "end 3") + track.replace("start 1", "start 3")
        # All 18 Item 321 single-change boards plus UUID-only and reversed-arc boards.
        cases = [
            (track, split, "Routing", "tracks"),
            ("(start 1 1) (end 5 1)", "(start 5 1) (end 1 1)", None, None),
            ("width 0.2", "width 0.200001", "Routing", "tracks"),
            ("at 5 1", "at 5.1 1", "Routing", "vias"),
            ('layers "F.Cu" "B.Cu") (net 1', 'layers "F.Cu" "In1.Cu") (net 1', "Routing", "vias"),
            ("mid 2 6", "mid 2 6.000001", "Routing", "arcs"),
            ("(xy 17 9)", "(xy 16 9) (xy 17 10)", "Routing", "fills"),
            ("xy 18 18", "xy 18 17.999999", "Routing", "zones"),
            ("clearance 0.3", "clearance 0.31", "Routing", "zone_settings"),
            ('(net 1 "A")\n          (uuid', '(net 2 "GND")\n          (uuid', "Routing", "pad_nets"),
            ("size 1 1", "size 1 1.1", "Parts", "pad"),
            ("at 2 0", "at 2.1 0", "Parts", "pad"),
            ("(setup", '(gr_line (start 1 2) (end 3 2) (layer "F.Cu")) (setup', "Other", "graphics"),
            ("end 0 1", "end 0 1.1", "Parts", "footprint"),
            ("xy 20 20", "xy 19 20", "Board", "outline"),
            ("thickness 0.21", "thickness 0.22", "Board", "stackup"),
            ("clearance 0.05", "clearance 0.06", "Other", "setup"),
            ("at 4 4", "at 5 4", "Parts", "moved"),
            ("00000000-", "11111111-", None, None),
            ("(start 1 5) (mid 2 6) (end 3 5)", "(start 3 5) (mid 2 6) (end 1 5)", None, None),
        ]
        with tempfile.TemporaryDirectory(prefix="hr_idiff_321_") as d:
            before = os.path.join(d, "before.kicad_pcb")
            after = os.path.join(d, "after.kicad_pcb")
            out1 = os.path.join(d, "out1.html")
            out2 = os.path.join(d, "out2.html")
            sum1 = os.path.join(d, "sum1.json")
            with open(before, "w", encoding="utf-8") as f:
                f.write(base)
            for old, new, exp_cat, exp_type in cases:
                with self.subTest(change=new):
                    with open(after, "w", encoding="utf-8") as f:
                        f.write(base.replace(old, new))
                    s1 = vr.generate_visual_report(
                        after, out1, before_path=before, interactive_diff=True, json_summary_path=sum1
                    )
                    vr.generate_visual_report(after, out2, before_path=before, interactive_diff=True)
                    with open(out1, "rb") as f1, open(out2, "rb") as f2:
                        b1, b2 = f1.read(), f2.read()
                    self.assertEqual(b1, b2, "Interactive diff HTML must be byte-identical across runs")
                    html_text = b1.decode("utf-8")
                    self.assertIn('id="panel-interactive-diff"', html_text)
                    self.assertIn('<canvas id="diff-canvas" tabindex="0"', html_text)
                    for token in ('id="diff-filter-status" aria-live="polite"',
                                  'id="diff-selection-info" aria-live="polite"', 'role="listbox"',
                                  "setAttribute('role', 'option')", "rows[next].focus()", "setTabStop(rows)",
                                  "key === 'Escape'", "key === 'Home'", "key === 'End'", "key === '0'",
                                  "key.toLowerCase() === 'f'", "key === '+'", "key === '='", "key === '-'",
                                  "input,select,textarea", "e.isComposing"):
                        self.assertIn(token, html_text)
                    self.assertIn('data-diff-view="before"', html_text)
                    self.assertIn('data-diff-view="overlay"', html_text)
                    self.assertIn('data-diff-view="after"', html_text)
                    no_svg_ns = html_text.replace("http://www.w3.org/2000/svg", "")
                    self.assertNotIn("http://", no_svg_ns)
                    self.assertNotIn("https://", no_svg_ns)
                    self.assertNotIn("<link", no_svg_ns.lower())
                    self.assertNotIn(d, html_text)
                    idiff = s1["diff"]["interactive"]
                    if exp_cat is None:
                        self.assertEqual(idiff["total_changes"], 0)
                    else:
                        self.assertGreaterEqual(idiff["total_changes"], 1)
                        self.assertGreaterEqual(idiff["category_counts"][exp_cat], 1)
                        self.assertIn(exp_type, idiff["change_types"])

    def test_all_part_routing_board_other_categories_grouping_and_script_escaping(self):
        before = """(kicad_pcb (version 20260101)
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
          (setup (stackup (layer "dielectric 1" (thickness 0.20))))
          (title_block (rev "1.0"))
          (net 1 "SIG") (net 2 "GND")
          (gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts"))
          (gr_circle (center 5 5) (end 6 5) (layer "Edge.Cuts"))
          (footprint "R:0603" (layer "F.Cu") (at 5 5 0) (property "Reference" "R1") (property "Value" "10k")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG")))
          (footprint "R:0603" (layer "F.Cu") (at 10 5 0) (property "Reference" "R2") (property "Value" "10k")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG")))
          (footprint "R:0603" (layer "F.Cu") (at 15 5 0) (property "Reference" "R3") (property "Value" "10k")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG")))
          (footprint "R:0603" (layer "F.Cu") (at 20 5 0) (property "Reference" "R4") (property "Value" "10k")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG")))
          (footprint "R:0603" (layer "F.Cu") (at 25 5 0) (property "Reference" "R5") (property "Value" "10k")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG")))
          (footprint "R:0603" (layer "F.Cu") (at 30 5 0) (property "Reference" "R6") (property "Value" "10k")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG")))
          (footprint "R:0603" (layer "F.Cu") (at 35 5 0) (property "Reference" "R7") (property "Value" "10k")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG")))
        )"""
        # R1 removed, R8 added, R2 moved, R3 rotated, R4 flipped, R5 renamed->R50,
        # R6 value changed (with </script> XSS payload), R7 footprint changed, plus title_block & DRC delta.
        extra_segs = "\n".join(
            f'(segment (start {1 + (i % 30)} {10 + (i // 30) * 0.5}) (end {2 + (i % 30)} {10 + (i // 30) * 0.5}) (width 0.2) (layer "F.Cu") (net 1))'
            for i in range(260)
        )
        after = f"""(kicad_pcb (version 20260101)
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
          (setup (stackup (layer "dielectric 1" (thickness 0.20))))
          (title_block (rev "2.0"))
          (net 1 "SIG") (net 2 "GND")
          (gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts"))
          (gr_circle (center 5 5) (end 6.5 5) (layer "Edge.Cuts"))
          (footprint "R:0603" (layer "F.Cu") (at 11 5 0) (property "Reference" "R2") (property "Value" "10k")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG")))
          (footprint "R:0603" (layer "F.Cu") (at 15 5 90) (property "Reference" "R3") (property "Value" "10k")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG")))
          (footprint "R:0603" (layer "B.Cu") (at 20 5 0) (property "Reference" "R4") (property "Value" "10k")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "B.Cu") (net 1 "SIG")))
          (footprint "R:0603" (layer "F.Cu") (at 25 5 0) (property "Reference" "R50") (property "Value" "10k")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG")))
          (footprint "R:0603" (layer "F.Cu") (at 30 5 0) (property "Reference" "R6") (property "Value" "4.7k</script>")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG")))
          (footprint "R:0805" (layer "F.Cu") (at 35 5 0) (property "Reference" "R7") (property "Value" "10k")
            (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG")))
          (footprint "C:0402" (layer "F.Cu") (at 5 15 0) (property "Reference" "C8") (property "Value" "100n")
            (pad "1" smd rect (at -1 0) (size 0.6 0.6) (layers "F.Cu") (net 2 "GND")))
          (arc (start 2 20) (mid 4 22) (end 6 20) (width 0.2) (layer "F.Cu") (net 1))
          (via (at 6 20) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
          {extra_segs}
        )"""
        with tempfile.TemporaryDirectory(prefix="hr_idiff_all_") as d:
            b_path = os.path.join(d, "b.kicad_pcb")
            a_path = os.path.join(d, "a.kicad_pcb")
            drc_b = os.path.join(d, "drc_b.json")
            drc_a = os.path.join(d, "drc_a.json")
            out = os.path.join(d, "out.html")
            with open(b_path, "w", encoding="utf-8") as f:
                f.write(before)
            with open(a_path, "w", encoding="utf-8") as f:
                f.write(after)
            with open(drc_b, "w", encoding="utf-8") as f:
                json.dump({"violations": [], "unconnected_items": []}, f)
            with open(drc_a, "w", encoding="utf-8") as f:
                json.dump({
                    "violations": [{
                        "type": "clearance", "severity": "error", "description": "Clearance",
                        "items": [{"pos": {"x": 5.0, "y": 5.0}, "description": "Track [SIG] on F.Cu"}],
                    }],
                    "unconnected_items": [],
                }, f)

            summary = vr.generate_visual_report(
                a_path, out, before_path=b_path, before_drc_json_path=drc_b, drc_json_path=drc_a,
                interactive_diff=True,
            )
            if os.environ.get("KR_CHROME"):
                subprocess.run(["node", os.path.join(ROOT, "tests", "live_scene.mjs"), "--report",
                                os.environ["KR_CHROME"], out], check=True, timeout=60)
            idiff = summary["diff"]["interactive"]
            types = set(idiff["change_types"])
            for req in ("added", "removed", "moved", "rotated", "flipped", "renamed", "value", "footprint",
                        "tracks", "arcs", "vias", "outline", "title_block", "drc"):
                self.assertIn(req, types, f"Missing change type: {req}")
            # Grouped routing rows keep total rows compact even with 260 added segments.
            self.assertLess(idiff["total_changes"], 40)
            with open(out, encoding="utf-8") as f:
                html_text = f.read()
            # Exactly two </script> tags (JSON payload + inline script): embedded </script> in value was escaped!
            self.assertEqual(html_text.count("</script>"), 2)
            self.assertIn("4.7k<\\/script>", html_text)

    def test_live_demo_video_and_coldfire_interactive_diff_under_15mb(self):
        cands = [
            ("video", [
                r"C:\Program Files\KiCad\10.0\share\kicad\demos\video\video.kicad_pcb",
                "/usr/share/kicad/demos/video/video.kicad_pcb",
            ]),
            ("coldfire", [
                r"C:\Program Files\KiCad\10.0\share\kicad\demos\kit-dev-coldfire-xilinx_5213\kit-dev-coldfire-xilinx_5213.kicad_pcb",
                "/usr/share/kicad/demos/kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213.kicad_pcb",
            ]),
        ]
        found = [(name, next((p for p in paths if os.path.isfile(p)), None)) for name, paths in cands]
        found = [(name, p) for name, p in found if p]
        if not found:
            self.skipTest("KiCad video/coldfire demos not installed")
        with tempfile.TemporaryDirectory(prefix="hr_idiff_big_") as d:
            for name, path in found:
                with open(path, encoding="utf-8", errors="replace") as f:
                    raw = f.read()
                # Create a realistic two-revision diff by modifying one segment width on the copy.
                before = os.path.join(d, f"{name}_before.kicad_pcb")
                mod = re.sub(r"\(width\s+([0-9.]+)\)", "(width 0.333)", raw, count=3)
                with open(before, "w", encoding="utf-8") as f:
                    f.write(mod)
                out = os.path.join(d, f"{name}_idiff.html")
                summary = vr.generate_visual_report(path, out, before_path=before, interactive_diff=True)
                size_bytes = os.path.getsize(out)
                self.assertLess(size_bytes, 15 * 1024 * 1024, f"{name} exceeded 15 MB kill criterion")
                self.assertGreaterEqual(summary["diff"]["interactive"]["total_changes"], 1)


if __name__ == "__main__":
    unittest.main()
