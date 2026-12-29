#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan Item 126: Python tests for compare_routes per-net-group tables,
zone DRC localization, preflight.editor-lock CLI refusal, and tool hygiene."""

import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import compare_routes as cr  # noqa: E402


def _make_board_dict(board_name, net_tracks, zone_nets=()):
    """Build a synthetic compare_routes board dict with pads, tracks, and vias."""
    nets = {}
    for net_name, spec in net_tracks.items():
        pads = spec["pads"]
        tracks = spec.get("tracks", [])
        vias = spec.get("vias", [])
        links = spec.get("links", [])
        nets[net_name] = {
            "pads": pads,
            "tracks": tracks,
            "vias": vias,
            "links": links,
        }
    return {
        "board": board_name,
        "nets": nets,
        "zone_nets": list(zone_nets),
        "kicad_unconnected": 0,
    }


def _minimal_pcb_text():
    return (
        '(kicad_pcb (version 20241229) (generator "item126_test")\n'
        '  (general (thickness 1.6))\n'
        '  (layers\n'
        '    (0 "F.Cu" signal)\n'
        '    (31 "B.Cu" signal)\n'
        '    (37 "F.SilkS" user "F.Silkscreen")\n'
        '    (44 "Edge.Cuts" user)\n'
        '    (47 "F.CrtYd" user "F.Courtyard")\n'
        '  )\n'
        '  (net 0 "")\n'
        '  (net 1 "GND")\n'
        '  (gr_rect (start 0 0) (end 30 20) (stroke (width 0.1)) (fill none) (layer "Edge.Cuts"))\n'
        '  (footprint "Test:R" (layer "F.Cu") (at 10 10)\n'
        '    (property "Reference" "R1" (at 0 -2) (layer "F.SilkS") (hide yes))\n'
        '    (fp_rect (start -1 -1) (end 1 1) (layer "F.CrtYd"))\n'
        '    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "GND"))\n'
        '  )\n'
        ')\n'
    )


class BoardWorkflowChecks126Tests(unittest.TestCase):
    def test_classify_net_group_categories(self):
        self.assertEqual(cr.classify_net_group("GND"), "ground")
        self.assertEqual(cr.classify_net_group("AGND"), "ground")
        self.assertEqual(cr.classify_net_group("+3V3"), "power")
        self.assertEqual(cr.classify_net_group("VBUS"), "power")
        self.assertEqual(cr.classify_net_group("RAIL_A", plane_nets={"RAIL_A"}), "power")
        self.assertEqual(cr.classify_net_group("SPI_SCK"), "clock")
        self.assertEqual(cr.classify_net_group("USB_DP"), "diff_pair")
        self.assertEqual(cr.classify_net_group("DATA0"), "bus")
        self.assertEqual(cr.classify_net_group("RESET"), "signal")
        self.assertEqual(cr.classify_net_group("RESET", custom_groups={"RESET": "control"}), "control")

    def test_per_net_group_before_after_table_and_markdown(self):
        p0 = {"ref": "U1", "pin": "1", "x": 0.0, "y": 0.0, "layers": ["F.Cu"]}
        p1 = {"ref": "U2", "pin": "1", "x": 10.0, "y": 0.0, "layers": ["F.Cu"]}

        a = _make_board_dict("demo", {
            "GND": {
                "pads": [p0, p1],
                "tracks": [{"x1": 0.0, "y1": 0.0, "x2": 10.0, "y2": 0.0, "layer": "F.Cu", "width": 0.5}],
                "vias": [{"x": 5.0, "y": 0.0, "size": 0.6}],
                "links": [["p0", "t0"], ["t0", "p1"]],
            },
            "+5V": {
                "pads": [p0, p1],
                "tracks": [{"x1": 0.0, "y1": 0.0, "x2": 12.0, "y2": 0.0, "layer": "F.Cu", "width": 0.5}],
                "vias": [],
                "links": [["p0", "t0"], ["t0", "p1"]],
            },
            "SPI_CLK": {
                "pads": [p0, p1],
                "tracks": [{"x1": 0.0, "y1": 0.0, "x2": 14.0, "y2": 0.0, "layer": "F.Cu", "width": 0.2}],
                "vias": [{"x": 2.0, "y": 0.0, "size": 0.6}, {"x": 8.0, "y": 0.0, "size": 0.6}],
                "links": [["p0", "t0"], ["t0", "p1"]],
            },
            "USB_DP": {
                "pads": [p0, p1],
                "tracks": [{"x1": 0.0, "y1": 0.0, "x2": 8.0, "y2": 0.0, "layer": "F.Cu", "width": 0.2}],
                "vias": [],
                "links": [["p0", "t0"], ["t0", "p1"]],
            },
        }, zone_nets=("GND", "+5V"))

        b = _make_board_dict("demo", {
            "GND": {
                "pads": [p0, p1],
                "tracks": [{"x1": 0.0, "y1": 0.0, "x2": 9.0, "y2": 0.0, "layer": "F.Cu", "width": 0.5}],
                "vias": [],
                "links": [["p0", "t0"], ["t0", "p1"]],
            },
            "+5V": {
                "pads": [p0, p1],
                "tracks": [{"x1": 0.0, "y1": 0.0, "x2": 10.0, "y2": 0.0, "layer": "F.Cu", "width": 0.5}],
                "vias": [{"x": 5.0, "y": 0.0, "size": 0.6}],
                "links": [["p0", "t0"], ["t0", "p1"]],
            },
            "SPI_CLK": {
                "pads": [p0, p1],
                "tracks": [{"x1": 0.0, "y1": 0.0, "x2": 11.0, "y2": 0.0, "layer": "F.Cu", "width": 0.2}],
                "vias": [{"x": 5.0, "y": 0.0, "size": 0.6}],
                "links": [["p0", "t0"], ["t0", "p1"]],
            },
            "USB_DP": {
                "pads": [p0, p1],
                "tracks": [{"x1": 0.0, "y1": 0.0, "x2": 8.5, "y2": 0.0, "layer": "F.Cu", "width": 0.2}],
                "vias": [],
                "links": [["p0", "t0"], ["t0", "p1"]],
            },
        }, zone_nets=("GND", "+5V"))

        res = cr.compare(a, b)
        self.assertIn("net_groups", res)
        by_group = {g["group"]: g for g in res["net_groups"]}
        self.assertEqual(list(by_group.keys()), ["ground", "power", "clock", "diff_pair"])
        self.assertAlmostEqual(by_group["ground"]["delta_track_mm"], -1.0, places=3)
        self.assertEqual(by_group["ground"]["delta_vias"], -1)
        self.assertAlmostEqual(by_group["power"]["delta_track_mm"], -2.0, places=3)
        self.assertEqual(by_group["power"]["delta_vias"], 1)
        self.assertAlmostEqual(by_group["clock"]["delta_track_mm"], -3.0, places=3)
        self.assertEqual(by_group["clock"]["delta_vias"], -1)

        md = cr.render(a, b, res, ("Before", "After"))
        self.assertIn("## Per-net-group length and vias", md)
        self.assertIn("| ground | 1 | 10.0 | 9.0 | -1.0 | 1 | 0 | -1 |", md)
        self.assertIn("| clock | 1 | 14.0 | 11.0 | -3.0 | 2 | 1 | -1 |", md)

    def test_localize_zone_drc_violations_nearest_pad(self):
        board = _make_board_dict("drc_demo", {
            "GND": {
                "pads": [
                    {"ref": "U1", "pin": "4", "x": 12.0, "y": 14.0, "layers": ["F.Cu"]},
                    {"ref": "U2", "pin": "2", "x": 40.0, "y": 35.0, "layers": ["F.Cu"]},
                    {"ref": "J1", "pin": "1", "x": 5.0, "y": 5.0, "layers": ["B.Cu"]},
                ],
            },
        }, zone_nets=("GND",))
        drc = {
            "violations": [
                {
                    "type": "copper_sliver",
                    "severity": "warning",
                    "description": "Copper sliver on zone",
                    "layer": "F.Cu",
                    "items": [
                        {"description": "Zone [GND] on F.Cu", "pos": {"x": 1.0, "y": 1.0}},
                    ],
                },
                {
                    "type": "clearance",
                    "severity": "error",
                    "description": "Track clearance",
                    "items": [
                        {"description": "Track [SIG]", "pos": {"x": 10.0, "y": 10.0}},
                    ],
                },
            ],
        }
        loc = cr.localize_zone_drc_violations(drc, board)
        self.assertEqual(len(loc), 2)
        # Same-layer F.Cu pad U1-4 is preferred over closer B.Cu pad J1-1.
        self.assertTrue(loc[0]["localized_to_pad"])
        self.assertEqual(loc[0]["nearest_pad"], "U1-4")
        self.assertEqual(loc[0]["localized_pos"], {"x": 12.0, "y": 14.0})
        self.assertEqual(loc[0]["original_pos"], {"x": 1.0, "y": 1.0})
        # Non-zone violation stays untouched.
        self.assertNotIn("localized_to_pad", loc[1])

    def test_no_import_pcbnew_in_tools(self):
        pattern = re.compile(r"^\s*(?:import\s+pcbnew|from\s+pcbnew\s+import)\b", re.M)
        offenders = []
        for path in sorted((ROOT / "tools").rglob("*.py")):
            text = path.read_text(encoding="utf-8")
            if pattern.search(text):
                offenders.append(str(path.relative_to(ROOT)))
        self.assertEqual(offenders, [], f"Unexpected import pcbnew in tools/: {offenders}")

    def test_cli_editor_lock_and_audit_checks_not_run(self):
        router_bin = os.environ.get("KR_ROUTER")
        if not router_bin or not Path(router_bin).exists():
            self.skipTest("KR_ROUTER not set")
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            in_pcb = td_path / "sample.kicad_pcb"
            out_pcb = td_path / "sample_out.kicad_pcb"
            audit_json = td_path / "audit.json"
            in_pcb.write_text(_minimal_pcb_text(), encoding="utf-8")

            # Clean read-only audit emits verdict.checks_not_run in JSON.
            r_audit = subprocess.run(
                [router_bin, "--pcb-in", str(in_pcb), "--audit-board", "--audit-json", str(audit_json)],
                capture_output=True, text=True, check=False,
            )
            self.assertIn(r_audit.returncode, (0, 2, 3), r_audit.stderr)
            payload = json.loads(audit_json.read_text(encoding="utf-8"))
            self.assertIn("verdict", payload)
            self.assertIn("checks_not_run", payload["verdict"])

            # Editor lock beside input triggers preflight.editor-lock.
            lock_in = td_path / "~sample.kicad_pcb.lck"
            lock_in.write_text("pid=42\n", encoding="utf-8")
            r_pre = subprocess.run(
                [router_bin, "--input", str(in_pcb), "--preflight"],
                capture_output=True, text=True, check=False,
            )
            self.assertNotEqual(r_pre.returncode, 0)
            self.assertIn("preflight.editor-lock", r_pre.stderr + r_pre.stdout)
            lock_in.unlink()

            # Editor lock beside output refuses native write.
            lock_out = td_path / "~sample_out.kicad_pcb.lck"
            lock_out.write_text("pid=99\n", encoding="utf-8")
            r_write = subprocess.run(
                [router_bin, "--pcb-in", str(in_pcb), "--pcb-out", str(out_pcb), "--audit-board"],
                capture_output=True, text=True, check=False,
            )
            self.assertNotEqual(r_write.returncode, 0)
            self.assertIn("preflight.editor-lock", r_write.stderr)
            self.assertFalse(out_pcb.exists())


if __name__ == "__main__":
    unittest.main()
