#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 408: four-layer named xSignal tuning, audit and live KiCad 10.0.9 DRC check."""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import review_record as rr  # noqa: E402


def build_four_layer_fixture():
    """Build the four-layer fixture with (a) SE through R1, (b) diff pair through C1/C2 across
    F.Cu and In1.Cu with vias, and (c) four byte-lane signals DQ0..DQ3 through R2..R5."""
    seq = [1]

    def uid():
        val = f"40810000-0000-4000-8000-{seq[0]:012d}"
        seq[0] += 1
        return val

    nets = [""]
    net_map = {"": 0}

    def net_id(name):
        if name not in net_map:
            net_map[name] = len(nets)
            nets.append(name)
        return net_map[name]

    fps = []
    segs = []
    vias = []
    zones = []

    def add_ic(ref, x_mm, rows):
        lines = [
            f'  (footprint "Test:IC" (layer "F.Cu") (uuid "{uid()}")',
            f'    (at {x_mm} 0)',
            f'    (property "Reference" "{ref}" (at 0 -2 0) (layer "F.SilkS") (uuid "{uid()}"))',
            f'    (property "Value" "IC" (at 0 2 0) (layer "F.Fab") (uuid "{uid()}"))',
        ]
        for idx, (y_mm, nname) in enumerate(rows, 1):
            nid = net_id(nname)
            lines.append(
                f'    (pad "{idx}" smd rect (at 0 {y_mm}) (size 0.8 0.8) '
                f'(layers "F.Cu" "F.Paste" "F.Mask") (net {nid} "{nname}") (uuid "{uid()}"))'
            )
        lines.append("  )")
        fps.append("\n".join(lines))

    def add_passive(ref, value, x_mm, y_mm, na, nb):
        ia, ib = net_id(na), net_id(nb)
        fps.append("\n".join([
            f'  (footprint "Test:R0603" (layer "F.Cu") (uuid "{uid()}")',
            f'    (at {x_mm} {y_mm})',
            f'    (property "Reference" "{ref}" (at 0 -1.5 0) (layer "F.SilkS") (uuid "{uid()}"))',
            f'    (property "Value" "{value}" (at 0 1.5 0) (layer "F.Fab") (uuid "{uid()}"))',
            f'    (pad "1" smd rect (at -0.8 0) (size 0.8 0.8) (layers "F.Cu" "F.Paste" "F.Mask") '
            f'(net {ia} "{na}") (uuid "{uid()}"))',
            f'    (pad "2" smd rect (at 0.8 0) (size 0.8 0.8) (layers "F.Cu" "F.Paste" "F.Mask") '
            f'(net {ib} "{nb}") (uuid "{uid()}"))',
            "  )",
        ]))

    def add_seg(x1, y1, x2, y2, w_mm, layer, nname):
        segs.append(
            f'  (segment (start {x1} {y1}) (end {x2} {y2}) (width {w_mm}) '
            f'(layer "{layer}") (net {net_id(nname)}) (uuid "{uid()}"))'
        )

    def add_via(x, y, nname):
        vias.append(
            f'  (via (at {x} {y}) (size 0.45) (drill 0.2) '
            f'(layers "F.Cu" "B.Cu") (net {net_id(nname)}) (uuid "{uid()}"))'
        )

    add_ic("U1", 10.0, [
        (10.0, "SE_A"), (22.0, "DP_A_P"), (26.0, "DP_A_N"),
        (42.0, "DQ0_A"), (52.0, "DQ1_A"), (62.0, "DQ2_A"), (72.0, "DQ3_A"),
    ])
    add_ic("U2", 90.0, [
        (10.0, "SE_B"), (22.0, "DP_B_P"), (26.0, "DP_B_N"),
        (42.0, "DQ0_B"), (52.0, "DQ1_B"), (62.0, "DQ2_B"), (72.0, "DQ3_B"),
    ])

    add_passive("R1", "33R", 50.0, 10.0, "SE_A", "SE_B")
    add_seg(10.0, 10.0, 49.2, 10.0, 0.2, "F.Cu", "SE_A")
    add_seg(50.8, 10.0, 90.0, 10.0, 0.2, "F.Cu", "SE_B")
    zones.append("\n".join([
        f'  (zone (net 0) (net_name "") (layer "F.Cu") (uuid "{uid()}")',
        '    (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) '
        '(copperpour not_allowed) (footprints allowed))',
        '    (polygon (pts (xy 15 5.5) (xy 45 5.5) (xy 45 9) (xy 15 9)))',
        "  )",
    ]))

    add_passive("C1", "100nF", 48.0, 22.0, "DP_A_P", "DP_B_P")
    add_passive("C2", "100nF", 48.0, 26.0, "DP_A_N", "DP_B_N")
    add_seg(10.0, 22.0, 22.0, 22.0, 0.20, "F.Cu", "DP_A_P")
    add_seg(22.0, 22.0, 22.0, 20.0, 0.20, "F.Cu", "DP_A_P")
    add_seg(22.0, 20.0, 32.0, 20.0, 0.20, "F.Cu", "DP_A_P")
    add_seg(32.0, 20.0, 32.0, 22.0, 0.20, "F.Cu", "DP_A_P")
    add_seg(32.0, 22.0, 47.2, 22.0, 0.20, "F.Cu", "DP_A_P")
    add_seg(10.0, 26.0, 47.2, 26.0, 0.20, "F.Cu", "DP_A_N")
    for y_mm, nname in ((22.0, "DP_B_P"), (26.0, "DP_B_N")):
        add_seg(48.8, y_mm, 52.0, y_mm, 0.20, "F.Cu", nname)
        add_via(52.0, y_mm, nname)
        add_seg(52.0, y_mm, 86.0, y_mm, 0.20, "In1.Cu", nname)
        add_via(86.0, y_mm, nname)
        add_seg(86.0, y_mm, 90.0, y_mm, 0.20, "F.Cu", nname)

    for idx, (y_mm, detour) in enumerate(((42.0, 0.0), (52.0, 1.0), (62.0, 2.0), (72.0, 3.0))):
        na, nb = f"DQ{idx}_A", f"DQ{idx}_B"
        add_passive(f"R{idx + 2}", "22R", 50.0, y_mm, na, nb)
        add_seg(10.0, y_mm, 49.2, y_mm, 0.2, "F.Cu", na)
        if detour > 0.0:
            add_seg(50.8, y_mm, 60.0, y_mm, 0.2, "F.Cu", nb)
            add_seg(60.0, y_mm, 60.0, y_mm + detour, 0.2, "F.Cu", nb)
            add_seg(60.0, y_mm + detour, 75.0, y_mm + detour, 0.2, "F.Cu", nb)
            add_seg(75.0, y_mm + detour, 75.0, y_mm, 0.2, "F.Cu", nb)
            add_seg(75.0, y_mm, 90.0, y_mm, 0.2, "F.Cu", nb)
        else:
            add_seg(50.8, y_mm, 90.0, y_mm, 0.2, "F.Cu", nb)

    header = [
        '(kicad_pcb (version 20241229) (generator "test_xsignal_kicad")',
        "  (general (thickness 1.54))",
        "  (layers",
        '    (0 "F.Cu" signal)',
        '    (1 "In1.Cu" signal)',
        '    (2 "In2.Cu" power)',
        '    (31 "B.Cu" signal)',
        '    (36 "B.SilkS" user)',
        '    (37 "F.SilkS" user)',
        '    (38 "B.Mask" user)',
        '    (39 "F.Mask" user)',
        '    (44 "Edge.Cuts" user)',
        '    (48 "B.Fab" user)',
        '    (49 "F.Fab" user)',
        "  )",
        "  (setup",
        "    (stackup",
        '      (layer "F.Cu" (type "copper") (thickness 0.035))',
        '      (layer "dielectric 1" (type "prepreg") (thickness 0.2) (material "FR4") (epsilon_r 4.2))',
        '      (layer "In1.Cu" (type "copper") (thickness 0.035))',
        '      (layer "dielectric 2" (type "core") (thickness 1.0) (material "FR4") (epsilon_r 4.6))',
        '      (layer "In2.Cu" (type "copper") (thickness 0.035))',
        '      (layer "dielectric 3" (type "prepreg") (thickness 0.2) (material "FR4") (epsilon_r 4.2))',
        '      (layer "B.Cu" (type "copper") (thickness 0.035))',
        "    )",
        "  )",
    ]
    net_lines = [f'  (net {i} "{name}")' for i, name in enumerate(nets)]
    edge = '  (gr_rect (start 0 0) (end 120 90) (stroke (width 0.1)) (layer "Edge.Cuts"))'
    return "\n".join(header + net_lines + [edge] + fps + zones + segs + vias + [")"]) + "\n"


def build_xsignal_config():
    xsignals = [
        {
            "name": "SE_CTRL",
            "start_pin": "U1-1",
            "end_pin": "U2-1",
            "series_components": [{"ref": "R1", "kind": "resistor", "propagation_delay_ps": 1.5}],
            "budget": {"min_length_mm": 86.0, "max_length_mm": 90.0},
        },
        {
            "name": "DP_LINK_P",
            "start_pin": "U1-2",
            "end_pin": "U2-2",
            "diff_pair_name": "DP_LINK",
            "polarity": "positive",
            "mate_xsignal": "DP_LINK_N",
            "series_components": [{"ref": "C1", "kind": "capacitor", "propagation_delay_ps": 2.0}],
            "budget": {"intra_pair_skew_ps": 1.5},
        },
        {
            "name": "DP_LINK_N",
            "start_pin": "U1-3",
            "end_pin": "U2-3",
            "diff_pair_name": "DP_LINK",
            "polarity": "negative",
            "mate_xsignal": "DP_LINK_P",
            "series_components": [{"ref": "C2", "kind": "capacitor", "propagation_delay_ps": 2.0}],
            "budget": {"intra_pair_skew_ps": 1.5},
        },
    ]
    byte_names = []
    for i in range(4):
        name = f"BYTE0_DQ{i}"
        byte_names.append(name)
        xsignals.append({
            "name": name,
            "group_name": "BYTE0",
            "start_pin": f"U1-{i + 4}",
            "end_pin": f"U2-{i + 4}",
            "series_components": [{"ref": f"R{i + 2}", "kind": "resistor", "propagation_delay_ps": 1.0}],
        })
    return {
        "schema_version": 1,
        "xsignals": xsignals,
        "xsignal_groups": [
            {"name": "BYTE0", "xsignal_names": byte_names, "tolerance_ps": 2.0, "time_matching": True}
        ],
    }


class XSignalKiCadTest(unittest.TestCase):
    def test_review_record_recognizes_xsignals_section(self):
        section = {
            "schema_version": 1,
            "status": "pass",
            "delay_model": "physical_stackup",
            "xsignal_count": 7,
            "group_count": 1,
            "diff_pair_count": 1,
            "findings": [],
        }
        row, = rr.audit_rows({"xsignals": section})
        self.assertEqual(row["key"], "xsignals")
        self.assertEqual(row["title"], "Named xSignals")
        self.assertEqual(row["finding_count"], 0)
        self.assertEqual(row["not_checked"], [])

    def test_four_layer_fixture_tune_audit_and_live_kicad_drc(self):
        router = os.environ.get("KR_ROUTER")
        if not router or not os.path.isfile(router):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("KR_ROUTER is required when KR_REQUIRE_LIVE=1")
            self.skipTest("KR_ROUTER not set")
        with tempfile.TemporaryDirectory(prefix="hr_xsignal_") as tmp:
            board_in = os.path.join(tmp, "fixture.kicad_pcb")
            board_out = os.path.join(tmp, "tuned.kicad_pcb")
            xsig_file = os.path.join(tmp, "xsignals.json")
            audit_json = os.path.join(tmp, "audit.json")
            audit_html = os.path.join(tmp, "audit.html")
            length_json = os.path.join(tmp, "length.json")

            with open(board_in, "w", encoding="utf-8") as f:
                f.write(build_four_layer_fixture())
            with open(xsig_file, "w", encoding="utf-8") as f:
                json.dump(build_xsignal_config(), f, indent=2)

            res_tune = subprocess.run(
                [router, "--match-lengths", board_in, "--xsignals", xsig_file,
                 "--time-matching", "--output", board_out, "--length-report", length_json],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(res_tune.returncode, 0, res_tune.stdout + res_tune.stderr)
            self.assertTrue(os.path.isfile(board_out))

            res_audit = subprocess.run(
                [router, "--pcb-in", board_out, "--xsignals", xsig_file,
                 "--audit-json", audit_json, "--report-html", audit_html],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(res_audit.returncode, 0, res_audit.stdout + res_audit.stderr)
            with open(audit_json, encoding="utf-8") as f:
                audit = json.load(f)
            xs = audit["xsignals"]
            self.assertEqual(xs["status"], "pass")
            self.assertEqual(xs["delay_model"], "physical_stackup")
            self.assertEqual(xs["xsignal_count"], 7)
            self.assertEqual(len(xs["findings"]), 0)
            self.assertLessEqual(xs["diff_pairs"][0]["abs_delay_skew_ps"], 1.501)
            self.assertLessEqual(xs["groups"][0]["spread_delay_ps"], 2.001)
            with open(length_json, encoding="utf-8") as f:
                members = json.load(f)["groups"][0]["members"]
            paths = {path["name"]: path for path in xs["xsignals"]}
            self.assertEqual({m["name"] for m in members}, set(paths))
            for member in members:
                path = paths[member["name"]]
                breakdown = member["breakdown"]
                self.assertEqual(breakdown["total_length_mm"], path["total_length_mm"])
                self.assertEqual(breakdown["total_delay_ps"], path["total_delay_ps"])
                self.assertEqual(breakdown["via_count"], path["via_count"])
                self.assertEqual(breakdown["series_components"], [s["ref"] for s in path["series_components"]])

            emc_config = os.path.join(tmp, "emc-config.json")
            emc_json = os.path.join(tmp, "emc.json")
            with open(emc_config, "w", encoding="utf-8") as f:
                json.dump({"schema_version": 1, "profile": "cispr32_a",
                           "signals": [{"net": "SE_A", "source_type": "clock",
                                        "frequency_mhz": 50.0, "rise_time_ns": 1.0}]}, f)
            combined = [router, "--pcb-in", board_out, "--emc-config", emc_config,
                        "--emc-profile", "cispr32_b", "--xsignals", xsig_file]
            res = subprocess.run(combined + ["--emc-json", emc_json, "--audit-json", audit_json,
                                             "--report-html", audit_html], capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            with open(audit_json, encoding="utf-8") as f:
                combined_audit = json.load(f)
            self.assertEqual(combined_audit["xsignals"], xs)
            with open(emc_json, encoding="utf-8") as f:
                emc = json.load(f)
            self.assertEqual(emc["profile"], "cispr32_b")
            self.assertFalse(emc["chamber_compliance_claim"])
            self.assertEqual(combined_audit["emc_audit"], emc)
            for flag in ("--emc-json", "--emc-html"):
                res = subprocess.run(combined + [flag, xsig_file], capture_output=True, text=True)
                self.assertNotEqual(res.returncode, 0)
                with open(xsig_file, encoding="utf-8") as f:
                    self.assertEqual(json.load(f), build_xsignal_config())

            kicad_cli = shutil.which("kicad-cli")
            if not kicad_cli:
                if os.environ.get("KR_REQUIRE_LIVE") == "1":
                    self.fail("kicad-cli required when KR_REQUIRE_LIVE=1")
                self.skipTest("kicad-cli not available")

            drc_before = os.path.join(tmp, "drc_before.json")
            drc_after = os.path.join(tmp, "drc_after.json")
            for pcb_file, out_file in ((board_in, drc_before), (board_out, drc_after)):
                proc = subprocess.run(
                    [kicad_cli, "pcb", "drc", "--format", "json", "--units", "mm",
                     "--severity-all", "--output", out_file, pcb_file],
                    capture_output=True, text=True, check=False,
                )
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            with open(drc_before, encoding="utf-8") as f:
                before = json.load(f)
            with open(drc_after, encoding="utf-8") as f:
                after = json.load(f)
            diff = rr.drc_difference(before, after)
            self.assertEqual(diff["new"], [], f"Unexpected new KiCad DRC violations: {diff['new']}")
            self.assertEqual(after.get("unconnected_items", []), [])


if __name__ == "__main__":
    unittest.main()
