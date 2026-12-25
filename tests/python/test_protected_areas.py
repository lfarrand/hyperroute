#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 359: live KiCad 10.0.9 round-trip and DRC verification for --protect-area."""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.normpath(os.path.join(HERE, "..", "..", "tools")))

import kicad_noswig as ns  # noqa: E402

KICAD_CLI = shutil.which("kicad-cli")
ROUTER = os.environ.get("KR_ROUTER", "")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"
LIVE = KICAD_CLI is not None and bool(ROUTER) and os.path.exists(ROUTER)


def _uid(n):
    return "00000000-0000-4000-8000-%012x" % n


def _smd_part(ref, x, y, layer, net_id, net_name, n):
    mask = "F.Mask" if layer == "F.Cu" else "B.Mask"
    return (
        f'(footprint "T:{ref}" (layer "{layer}") (uuid "{_uid(n)}") (at {x} {y}) '
        f'(property "Reference" "{ref}" (at 0 -1.5 0) (layer "F.SilkS") (hide yes) (uuid "{_uid(n + 1)}")) '
        f'(property "Value" "v" (at 0 1.5 0) (layer "F.Fab") (hide yes) (uuid "{_uid(n + 2)}")) (attr smd) '
        f'(pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "{layer}" "{mask}") '
        f'(net {net_id} "{net_name}") (uuid "{_uid(n + 3)}")))'
    )


def _fixture_pcb():
    parts = [
        # VCC pads inside ISLAND [15..25] x [8..22] on F.Cu
        _smd_part("U1", 17, 15, "F.Cu", 1, "VCC", 10),
        _smd_part("U2", 23, 15, "F.Cu", 1, "VCC", 20),
        # SIG pads flanking ISLAND on F.Cu
        _smd_part("R1", 10, 15, "F.Cu", 2, "SIG", 30),
        _smd_part("R2", 30, 15, "F.Cu", 2, "SIG", 40),
        # BOT_SIG pads flanking ISLAND on B.Cu
        _smd_part("R3", 10, 15, "B.Cu", 3, "BOT_SIG", 50),
        _smd_part("R4", 30, 15, "B.Cu", 3, "BOT_SIG", 60),
        # GND pads outside ISLAND on F.Cu
        _smd_part("J1", 5, 5, "F.Cu", 4, "GND", 70),
        _smd_part("J2", 35, 5, "F.Cu", 4, "GND", 80),
        _smd_part("J3", 5, 25, "F.Cu", 4, "GND", 90),
        _smd_part("J4", 35, 25, "F.Cu", 4, "GND", 100),
    ]
    return "\n".join([
        "(kicad_pcb",
        "  (version 20241229)",
        '  (generator "item359_test")',
        '  (generator_version "10.0")',
        "  (general (thickness 1.6))",
        "  (layers",
        '    (0 "F.Cu" signal)',
        '    (2 "B.Cu" signal)',
        '    (36 "B.Mask" user)',
        '    (37 "F.Mask" user)',
        '    (44 "Edge.Cuts" user)',
        "  )",
        "  (setup (pad_to_mask_clearance 0))",
        '  (net 0 "")',
        '  (net 1 "VCC")',
        '  (net 2 "SIG")',
        '  (net 3 "BOT_SIG")',
        '  (net 4 "GND")',
        f'  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts") (uuid "{_uid(1)}"))',
        f'  (zone (net 0) (net_name "") (layer "F.Cu") (uuid "{_uid(2)}") (name "ISLAND")',
        "    (hatch edge 0.5) (connect_pads (clearance 0)) (min_thickness 0.25)",
        "    (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))",
        "    (polygon (pts (xy 15 8) (xy 25 8) (xy 25 22) (xy 15 22)))",
        "  )",
        *parts,
        ")",
    ])


def _fixture_dru():
    return "\n".join([
        "(version 1)",
        '(rule "protect_island"',
        '  (layer "F.Cu")',
        '  (condition "A.intersectsArea(\'ISLAND\') && A.NetName != \'VCC\'")',
        "  (constraint disallow track via zone))",
    ])


class ProtectedAreaLiveTest(unittest.TestCase):
    def setUp(self):
        if not LIVE:
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but kicad-cli or KR_ROUTER is missing")
            self.skipTest("live KiCad 10.0.9 + KR_ROUTER required")

    def test_protect_area_passes_kicad_drc_with_custom_rule_and_generated_pour(self):
        with tempfile.TemporaryDirectory(prefix="kr_359_live_") as tmp:
            pcb_in = os.path.join(tmp, "board.kicad_pcb")
            dru_in = os.path.join(tmp, "board.kicad_dru")
            dsn_in = os.path.join(tmp, "board.dsn")
            ses_out = os.path.join(tmp, "routed.ses")
            pcb_out = os.path.join(tmp, "routed.kicad_pcb")
            dru_out = os.path.join(tmp, "routed.kicad_dru")
            drc_json = os.path.join(tmp, "drc.json")

            pcb_text = _fixture_pcb()
            with open(pcb_in, "w", encoding="utf-8") as f:
                f.write(pcb_text)
            with open(dru_in, "w", encoding="utf-8") as f:
                f.write(_fixture_dru())
            with open(dsn_in, "w", encoding="utf-8") as f:
                f.write(ns.export_dsn_text(pcb_text, "board.dsn", board_path=pcb_in))

            r = subprocess.run(
                [
                    ROUTER,
                    "--input", dsn_in,
                    "--output", ses_out,
                    "--pcb-in", pcb_in,
                    "--pcb-out", pcb_out,
                    "--protect-area", "ISLAND=VCC",
                    "--plane", "GND:F.Cu",
                    "--threads", "1",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(r.returncode, 0, msg=f"router failed:\n{r.stderr}")
            shutil.copyfile(dru_in, dru_out)

            drc = subprocess.run(
                [
                    KICAD_CLI, "pcb", "drc",
                    "--refill-zones",
                    "--severity-all",
                    "--format", "json",
                    "--output", drc_json,
                    pcb_out,
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(drc.returncode, 0, msg=f"kicad-cli drc failed:\n{drc.stderr}")
            with open(drc_json, encoding="utf-8") as f:
                report = json.load(f)
            all_viols = report.get("violations", [])
            errors = [v for v in all_viols if v.get("severity") == "error"]
            disallowed = [v for v in all_viols if v.get("type") == "items_not_allowed"]
            unconn = report.get("unconnected_items", [])
            self.assertEqual(errors, [], msg=f"KiCad DRC errors: {errors}")
            self.assertEqual(disallowed, [], msg=f"KiCad disallowed items: {disallowed}")
            self.assertEqual(unconn, [], msg=f"KiCad unconnected items: {unconn}")

    def test_unknown_zone_refused_by_cli(self):
        with tempfile.TemporaryDirectory(prefix="kr_359_unknown_") as tmp:
            pcb_in = os.path.join(tmp, "board.kicad_pcb")
            dsn_in = os.path.join(tmp, "board.dsn")
            ses_out = os.path.join(tmp, "routed.ses")
            pcb_text = _fixture_pcb()
            with open(pcb_in, "w", encoding="utf-8") as f:
                f.write(pcb_text)
            with open(dsn_in, "w", encoding="utf-8") as f:
                f.write(ns.export_dsn_text(pcb_text, "board.dsn", board_path=pcb_in))
            r = subprocess.run(
                [
                    ROUTER,
                    "--input", dsn_in,
                    "--output", ses_out,
                    "--pcb-in", pcb_in,
                    "--protect-area", "NO_SUCH_ZONE=VCC",
                    "--threads", "1",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("NO_SUCH_ZONE", r.stderr)


if __name__ == "__main__":
    unittest.main()
