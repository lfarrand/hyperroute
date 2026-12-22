# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Regression tests for Step 09 (glasgow_revC missing grid terminals trace)."""
import importlib.util
import json
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
SWEEP_DIR = os.path.join(ROOT, "bench", "sweeps", "2026-11-23_step09-glasgow-terminal-trace")
SCRIPT = os.path.join(SWEEP_DIR, "trace_glasgow.py")
EVIDENCE = os.path.join(SWEEP_DIR, "evidence.json")
FIXTURE = os.path.join(SWEEP_DIR, "fixture_glasgow_terminals.dsn")
README = os.path.join(SWEEP_DIR, "README.md")


def _load_module():
    spec = importlib.util.spec_from_file_location("trace_glasgow", SCRIPT)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


tg = _load_module()


class GeometryHelpers(unittest.TestCase):
    def test_keepout_frame_distance_distinguishes_rim_window_and_outside(self):
        outer = [(0.0, 0.0), (10000.0, 0.0), (10000.0, 10000.0), (0.0, 10000.0)]
        hole = [(2000.0, 2000.0), (8000.0, 2000.0), (8000.0, 8000.0), (2000.0, 8000.0)]
        self.assertEqual(tg.dist_pt_keepout_frame(1000.0, 5000.0, outer, hole), 0.0)
        self.assertAlmostEqual(tg.dist_pt_keepout_frame(5000.0, 5000.0, outer, hole), 3000.0)
        self.assertAlmostEqual(tg.dist_pt_keepout_frame(2500.0, 5000.0, outer, hole), 500.0)
        self.assertAlmostEqual(tg.dist_pt_keepout_frame(-500.0, 5000.0, outer, hole), 500.0)

    def test_dsn_sexpr_parse_handles_string_quote_and_windows_paths(self):
        sample = '(pcb "D:/foo\\bar.dsn" (parser (string_quote ")) (structure (keepout "" (polygon F.Cu 0 0 0 1 0 1 1) (window (polygon F.Cu 0 0 0 1 0 1 1)))))'
        tree = tg.dsn_sexpr_parse(sample)[0]
        self.assertEqual(tree[0], "pcb")
        self.assertEqual(tree[1], r"D:/foo\bar.dsn")
        struct = tg._find(tree, "structure")[0]
        ko = tg._find(struct, "keepout")[0]
        self.assertEqual(len(tg._find(ko, "window")), 1)

    def test_pad_distance_shapes(self):
        base = {"x_um": 0.0, "y_um": 0.0, "ca": 1.0, "sa": 0.0, "rratio": 0.25}
        circ = dict(base, shape="circle", sw_um=1000.0, sh_um=1000.0)
        self.assertEqual(tg.dist_pt_pad_local(400.0, 0.0, circ), 0.0)
        self.assertAlmostEqual(tg.dist_pt_pad_local(700.0, 0.0, circ), 200.0)
        oval_h = dict(base, shape="oval", sw_um=1000.0, sh_um=400.0)
        self.assertEqual(tg.dist_pt_pad_local(450.0, 0.0, oval_h), 0.0)
        self.assertAlmostEqual(tg.dist_pt_pad_local(0.0, 350.0, oval_h), 150.0)
        oval_v = dict(base, shape="oval", sw_um=400.0, sh_um=1000.0)
        self.assertEqual(tg.dist_pt_pad_local(0.0, 450.0, oval_v), 0.0)
        self.assertAlmostEqual(tg.dist_pt_pad_local(350.0, 0.0, oval_v), 150.0)
        rr = dict(base, shape="roundrect", sw_um=1000.0, sh_um=1000.0)
        self.assertEqual(tg.dist_pt_pad_local(0.0, 0.0, rr), 0.0)
        self.assertGreater(tg.dist_pt_pad_local(500.0, 500.0, rr), 0.0)
        rect = dict(base, shape="rect", sw_um=1000.0, sh_um=600.0)
        self.assertEqual(tg.dist_pt_pad_local(500.0, 300.0, rect), 0.0)
        self.assertAlmostEqual(tg.dist_pt_pad_local(600.0, 300.0, rect), 100.0)


class GlasgowEvidenceAndFixture(unittest.TestCase):
    def test_committed_evidence_matches_checked_in_glasgow_board(self):
        with open(EVIDENCE, encoding="utf-8") as f:
            stored = json.load(f)
        fresh = tg.analyze_pcb(tg.DEFAULT_PCB, tg.DEFAULT_PRO)
        for key, value in fresh.items():
            self.assertEqual(stored[key], value, key)

        rec = stored["reconciliation"]
        self.assertEqual(rec["kicad_connections"], 811)
        self.assertEqual(rec["unique_pcb_pad_connections"], 879)
        self.assertEqual(rec["intra_island_overlapping_merges"], 68)
        self.assertEqual(rec["router_connections_with_dup_pins"], 946)
        self.assertEqual(rec["kicad_routed_th_only"], 44)
        self.assertEqual(rec["unique_th_conns"], 102)
        self.assertEqual(rec["router_routed_with_dup_th"], 163)
        self.assertEqual(rec["unique_no_terminal_pads_current"], 961)
        self.assertEqual(rec["reported_no_terminal_notes_current"], 967)

        rej = stored["rejection_reasons_current_main"]
        self.assertEqual(rej["dropped_keepout_window_smd_unique"], 961)
        self.assertEqual(rej["duplicate_at_pin_repeat_notes"], 6)
        self.assertEqual(rej["total_reported"], 967)

        cf = stored["counterfactual_with_keepout_window"]
        self.assertEqual(cf["legal_unique_routable_pads"], 1105)
        self.assertEqual(cf["failed_unique_routable_pads"], 0)
        self.assertEqual(cf["tightest_foreign_pad_um"][0],
                         {"dist_um": 310.1, "pad": "D20-10", "net": "GND"})
        # Independently measured against all same-layer foreign pads.
        best = {row["pad"]: row["counterfactual_best_foreign_pad_um"]
                for row in fresh["representative_pads"]}
        self.assertEqual(best["RN1-1"], 710.0)
        self.assertEqual(best["C77-2"], 580.0)

    def test_exported_artifact_parser_and_cli_on_synthetic_files(self):
        with tempfile.TemporaryDirectory() as d:
            out_json = os.path.join(d, "out.json")
            dsn = os.path.join(d, "t.dsn")
            rep = os.path.join(d, "t.route.json")
            ci_rep = os.path.join(d, "ci.route.json")
            ses = os.path.join(d, "t.ses")
            with open(FIXTURE, encoding="utf-8") as f:
                dsn_text = f.read()
            with open(dsn, "w", encoding="utf-8") as f:
                f.write(dsn_text)
            fake_rep = {
                "connections": 10, "connections_routed": 2, "nets_to_route": 5, "nets_complete": 1,
                "grid_um": 100, "grid_nx": 305, "grid_ny": 205, "iterations": 1, "expansions": 42,
                "searches": 2, "notes": ["pad U_F1-1 (net N_SMD_FRONT) has no legal grid terminal"],
                "off_board_pads": [], "pins_not_found": [],
            }
            for p in (rep, ci_rep):
                with open(p, "w", encoding="utf-8") as f:
                    json.dump(fake_rep, f)
            with open(ses, "w", encoding="utf-8") as f:
                f.write("(session t.ses (routes (network_out (net A (wire (path In1.Cu 2000 0 0 1000 0))))))\n")

            proc = subprocess.run(
                [sys.executable, SCRIPT, "--dsn", dsn, "--route-json", rep, "--ses", ses,
                 "--ci-route-json", ci_rep, "--out", out_json],
                capture_output=True, text=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            with open(out_json, encoding="utf-8") as f:
                data = json.load(f)
            ea = data["exported_artifacts"]
            self.assertEqual(len(ea["dsn"]["keepouts"]), 2)
            self.assertTrue(all(k["window_count"] == 1 for k in ea["dsn"]["keepouts"]))
            self.assertTrue(ea["ci_45143482009_match"]["notes_identical"])
            self.assertEqual(ea["ses"], {"wire_paths_by_layer": {"In1.Cu": 1}, "vias": 0})

    def test_fixture_dsn_covers_all_five_mechanisms(self):
        with open(FIXTURE, encoding="utf-8") as f:
            tree = tg.dsn_sexpr_parse(f.read())[0]
        struct = tg._find(tree, "structure")[0]
        kos = tg._find(struct, "keepout")
        self.assertEqual(len(kos), 2)
        for ko in kos:
            self.assertEqual(len(tg._find(ko, "window")), 1)
        nw = tg._find(tree, "network")[0]
        nets = {n[1] for n in tg._find(nw, "net")}
        self.assertEqual(nets, {
            "N_SMD_FRONT", "N_SMD_BACK", "N_TH_INNER", "N_RIM_BLOCKED",
            "N_PITCH_BLOCKED", "N_PITCH_GUARD", "N_DUP_EXPLICIT",
        })

    def test_readme_quotes_reconciled_counts(self):
        with open(README, encoding="utf-8") as f:
            text = f.read()
        for token in ("961", "967", "44/811", "163/946", "1,105", "1,348,095", "00000000-0000-0000-0000-00005cca7240"):
            self.assertIn(token, text, token)


if __name__ == "__main__":
    unittest.main()
