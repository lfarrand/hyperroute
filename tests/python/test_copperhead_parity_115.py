#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Regression tests for Plan Item 115 Copperhead parity capabilities (Python + live CLI/KiCad)."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import placement_eval as pe  # noqa: E402


TWO_LAYER_PCB = """(kicad_pcb
  (version 20241229)
  (generator "pcbnew")
  (generator_version "10.0")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "GND")
  (net 2 "CLK_A")
  (net 3 "SIG_B")
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type default)) (layer "Edge.Cuts") (uuid "11111111-1111-4111-8111-111111111111"))
  (footprint "Connector_PinHeader:PinHeader_1x03"
    (layer "F.Cu")
    (uuid "22222222-2222-4222-8222-222222222221")
    (at 8 12)
    (property "Reference" "J1" (at 0 -2 0) (layer "F.SilkS"))
    (property "Value" "Conn_01x03" (at 0 2 0) (layer "F.Fab"))
    (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net 1 "GND"))
    (pad "2" thru_hole circle (at 0 2.54) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net 2 "CLK_A"))
    (pad "3" thru_hole circle (at 0 5.08) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net 3 "SIG_B"))
  )
  (footprint "Connector_PinHeader:PinHeader_1x03"
    (layer "F.Cu")
    (uuid "22222222-2222-4222-8222-222222222222")
    (at 32 12)
    (property "Reference" "J2" (at 0 -2 0) (layer "F.SilkS"))
    (property "Value" "Conn_01x03" (at 0 2 0) (layer "F.Fab"))
    (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net 1 "GND"))
    (pad "2" thru_hole circle (at 0 2.54) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net 2 "CLK_A"))
    (pad "3" thru_hole circle (at 0 5.08) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net 3 "SIG_B"))
  )
)
"""


class CopperheadParity115Tests(unittest.TestCase):
    def test_pcbworld_routability_formula(self):
        clean = pe.compute_pcbworld_routability(10, 10, 0, via_count=8, wirelength_mm=50.0, baseline_hpwl_mm=50.0)
        self.assertEqual(clean["formula_id"], "pcbworld_v1")
        self.assertAlmostEqual(clean["routability_score"], 100.0, places=4)

        drc1 = pe.compute_pcbworld_routability(10, 10, 1, via_count=8, wirelength_mm=50.0, baseline_hpwl_mm=50.0)
        self.assertAlmostEqual(drc1["routability_score"], 50.0, places=4)

        partial = pe.compute_pcbworld_routability(5, 10, 0, via_count=5, wirelength_mm=100.0, baseline_hpwl_mm=50.0)
        self.assertLess(partial["routability_score"], 50.0)
        self.assertGreater(partial["routability_score"], 40.0)

    def test_compactness_score_formula(self):
        res = pe.compute_compactness_score(40.0, 30.0, board_thickness_mm=1.6, via_count=10, copper_layers=2)
        self.assertAlmostEqual(res["bounding_volume_mm3"], 1920.0, places=4)
        self.assertAlmostEqual(res["via_term"], 500.0, places=4)
        self.assertAlmostEqual(res["layer_term"], 10000.0, places=4)
        self.assertAlmostEqual(res["total_score"], 12420.0, places=4)

    def test_dual_drc_count_modes_and_provenance(self):
        violations = [
            {"type": "clearance", "items": [{"uuid": "u1"}, {"uuid": "u2"}]},
            {"type": "clearance", "items": [{"uuid": "u2"}, {"uuid": "u1"}]},
            {"type": "silk_over_copper", "items": [{"uuid": "s1"}, {"uuid": "u1"}]},
            {"type": "unconnected_items", "items": [{"uuid": "p1"}, {"uuid": "p2"}]},
        ]
        counts = pe.count_drc_modes(violations)
        self.assertEqual(counts["raw_violations"], 4)
        self.assertEqual(counts["unique_affected_objects"], 3)
        self.assertEqual(counts["critical_raw"], 3)
        self.assertEqual(counts["critical_unique"], 2)
        self.assertEqual(counts["advisory_raw"], 1)
        self.assertEqual(counts["advisory_unique"], 1)

        prov = pe.build_report_provenance(
            benchmark_version="hyperroute-bench-v1",
            fab_profile="jlcpcb_2l_standard",
            checker_versions={"hyperroute": "0.1.0", "kicad_cli": "10.0.9"},
            budget="expansions=150000",
        )
        for key in ("benchmark_version", "fab_profile", "checker_versions", "budget"):
            self.assertIn(key, prov)
            self.assertTrue(prov[key])

    def test_zero_pcbnew_imports_in_tools(self):
        pat = re.compile(r"^\s*(?:import\s+pcbnew|from\s+pcbnew\s+import)\b", re.M)
        offenders = []
        for path in sorted((ROOT / "tools").rglob("*.py")):
            text = path.read_text(encoding="utf-8")
            if pat.search(text):
                offenders.append(str(path.relative_to(ROOT)))
        self.assertEqual(offenders, [], f"Forbidden import pcbnew found in: {offenders}")

    def test_live_cli_audit_probe_and_determinism(self):
        router = os.environ.get("KR_ROUTER", "")
        kicad_cli = shutil.which("kicad-cli")
        if not os.path.isfile(router) or not kicad_cli:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Set KR_ROUTER and install kicad-cli")
            self.skipTest("Requires KR_ROUTER and kicad-cli")

        with tempfile.TemporaryDirectory() as tmp:
            tmp_p = Path(tmp)
            pcb_path = tmp_p / "two_layer.kicad_pcb"
            board_bytes = TWO_LAYER_PCB.encode("utf-8")
            pcb_path.write_bytes(board_bytes)
            expected_sha = hashlib.sha256(board_bytes).hexdigest()

            # 1. Mismatched fab profile must fail cleanly.
            bad = subprocess.run(
                [router, "--pcb-in", str(pcb_path), "--audit-board", "--fab-profile", "jlcpcb_4l_standard"],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(bad.returncode, 1)
            self.assertIn("4 copper layers", bad.stderr)

            # 2. Matching fab profile produces audit JSON with SHA-256 digests and provenance.
            audit_json = tmp_p / "audit.json"
            good = subprocess.run(
                [
                    router,
                    "--pcb-in", str(pcb_path),
                    "--audit-board",
                    "--fab-profile", "jlcpcb_2l_standard",
                    "--audit-json", str(audit_json),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertIn(good.returncode, (0, 2), good.stderr)
            doc = json.loads(audit_json.read_text(encoding="utf-8"))
            self.assertEqual(doc["input_board_sha256"], expected_sha)
            self.assertEqual(doc["output_board_sha256"], expected_sha)
            self.assertEqual(doc["verdict"]["input_board_sha256"], expected_sha)
            self.assertEqual(doc["report_meta"]["fab_profile"], "jlcpcb_2l_standard")
            self.assertIn("benchmark_version", doc["report_meta"])
            self.assertIn("checker_versions", doc["report_meta"])
            self.assertIn("budget", doc["report_meta"])
            self.assertIn("drc_counts", doc)

            # 3. Critical-nets-only probe via placement_eval with live router + KiCad 10.0.9 DRC.
            probe = pe.run_critical_net_probe(
                "cand_2l",
                TWO_LAYER_PCB,
                ["CLK_A"],
                router=router,
                kicad_cli=kicad_cli,
                max_iterations=8,
                max_expansions=100000,
            )
            self.assertEqual(probe["execution_status"], "ok")
            self.assertEqual(probe["kicad_drc_new"], 0)
            self.assertEqual(probe["probed_nets"], ["CLK_A"])
            self.assertGreater(probe["pcbworld_routability"]["routability_score"], 0.0)
            self.assertGreater(probe["compactness_score"]["total_score"], 10000.0)
            self.assertEqual(probe["provenance"]["fab_profile"], "jlcpcb_2l_standard")

            # 4. 1t == 4t determinism with --auto-stitch and --power-width-fallback on native PCB out.
            (tmp_p / "t1").mkdir()
            (tmp_p / "t4").mkdir()
            out_1t = tmp_p / "t1" / "routed.kicad_pcb"
            out_4t = tmp_p / "t4" / "routed.kicad_pcb"
            dsn_path = tmp_p / "two_layer.dsn"
            dsn_path.write_text(pe.export_kicad_pcb_to_dsn(TWO_LAYER_PCB), encoding="utf-8")
            ses_1t = tmp_p / "t1" / "routed.ses"
            ses_4t = tmp_p / "t4" / "routed.ses"
            for th, ses_out, pcb_out in ((1, ses_1t, out_1t), (4, ses_4t, out_4t)):
                rc = subprocess.run(
                    [
                        router,
                        "--input", str(dsn_path),
                        "--output", str(ses_out),
                        "--pcb-in", str(pcb_path),
                        "--pcb-out", str(pcb_out),
                        "--auto-planes",
                        "--auto-stitch",
                        "--power-width-fallback",
                        "--threads", str(th),
                    ],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(rc.returncode, 0, rc.stderr)
            self.assertEqual(ses_1t.read_bytes(), ses_4t.read_bytes())

            # Verify 0 critical and 0 new KiCad DRC violations on routed output vs baseline.
            drc_base = tmp_p / "drc_base.json"
            drc_json = tmp_p / "drc.json"
            subprocess.run(
                [kicad_cli, "pcb", "drc", "--format", "json", "--output", str(drc_base), str(pcb_path)],
                capture_output=True,
                text=True,
                check=False,
            )
            subprocess.run(
                [kicad_cli, "pcb", "drc", "--format", "json", "--output", str(drc_json), str(out_1t)],
                capture_output=True,
                text=True,
                check=False,
            )
            base_viols = json.loads(drc_base.read_text(encoding="utf-8")).get("violations", [])
            routed_viols = json.loads(drc_json.read_text(encoding="utf-8")).get("violations", [])
            routed_modes = pe.count_drc_modes(routed_viols)
            self.assertEqual(routed_modes["critical_raw"], 0, routed_viols)
            self.assertLessEqual(len(routed_viols), len(base_viols), routed_viols)


if __name__ == "__main__":
    unittest.main()
