# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for plan item 16 / roadmap step 26 prerequisite-independent prep.

Offline cases (no KiCad, no router binary needed) verify:
  * deterministic candidate extraction from saved item-24, pc/0006, and krt-boards/0001 evidence;
  * deterministic generation and SHA-256 integrity of all six synthetic regression fixtures;
  * exact 2D/layer geometry oracle distinguishing genuine copper connectivity from mere lower
    via counts (deleted layer bridges, single-layer SMD layer switches, blind-via span limits,
    air gaps, dropped branches, and copper/keepout/edge/hole/width DRC violations);
  * CLI entry points of extract_candidates.py, make_fixtures.py, and oracle.py.

Live KiCad cases cross-check every fixture scenario against native KiCad 10 (`pcbnew`
`BuildConnectivity()` + `kicad-cli pcb drc`) when KiCad is available, and fail instead of
skipping when `KR_REQUIRE_LIVE=1`.
"""
import contextlib
import hashlib
import io
import json
import math
import os
from pathlib import Path
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
PREP = os.path.join(ROOT, "bench", "sweeps", "2026-11-23_item16-via-pair-prep")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, PREP)

import extract_candidates as ec  # noqa: E402
import make_fixtures as mf  # noqa: E402
import oracle  # noqa: E402

HAVE_KICAD = oracle.kicad_available()
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


class CandidateExtractionTests(unittest.TestCase):
    def test_parse_helpers_and_classification(self):
        self.assertEqual(
            ec.parse_via_cell("4 (0, 0) th only"),
            {"vias": 4, "escape": 0, "mid_route": 0, "th_only": True},
        )
        self.assertEqual(
            ec.parse_via_cell("6 (1, 5)"),
            {"vias": 6, "escape": 1, "mid_route": 5, "th_only": False},
        )
        self.assertEqual(
            ec.parse_via_cell("0"),
            {"vias": 0, "escape": 0, "mid_route": 0, "th_only": False},
        )
        with self.assertRaises(ValueError):
            ec.parse_via_cell("not a cell")

        self.assertEqual(
            ec.parse_route_cell("1/1, 4, 96.2, bottom_copper 63, top_copper 33"),
            {
                "routed": 1,
                "connections": 1,
                "vias": 4,
                "track_mm": 96.2,
                "layers": "bottom_copper 63, top_copper 33",
            },
        )
        with self.assertRaises(ValueError):
            ec.parse_route_cell("bad")

        self.assertEqual(
            ec.classify_candidate("signal", {"vias": 4, "escape": 0, "mid_route": 0, "th_only": True}),
            "th_only_even_pair",
        )
        self.assertEqual(
            ec.classify_candidate("signal", {"vias": 3, "escape": 0, "mid_route": 0, "th_only": True}),
            "th_only_odd_pin_switch",
        )
        self.assertEqual(
            ec.classify_candidate("plane", {"vias": 41, "escape": 30, "mid_route": 11, "th_only": False}),
            "plane_daisy_chain",
        )
        self.assertEqual(
            ec.classify_candidate("signal", {"vias": 6, "escape": 0, "mid_route": 6, "th_only": False}),
            "signal_mid_route_trunk",
        )
        self.assertEqual(
            ec.classify_candidate("signal", {"vias": 2, "escape": 1, "mid_route": 1, "th_only": False}),
            "signal_mid_route_single",
        )
        self.assertEqual(
            ec.classify_candidate("signal", {"vias": 6, "escape": 6, "mid_route": 0, "th_only": False}),
            "signal_escape_consolidation",
        )

    def test_committed_candidates_json_matches_saved_evidence(self):
        cand_path = os.path.join(PREP, "candidates.json")
        self.assertTrue(os.path.isfile(cand_path))
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            self.assertEqual(ec.main(["check", "--file", cand_path]), 0)

        with open(cand_path, encoding="utf-8") as f:
            data = json.load(f)
        self.assertEqual(data["plan_item"], 16)
        self.assertEqual(data["roadmap_step"], 26)
        self.assertEqual(data["prerequisite_step"], 23)
        self.assertEqual(data["status"], "prep_only_no_router_change")

        # PC 0006 reference arithmetic
        pc_math = data["pc_demo_baseline"]["item16_reference_math_against_pc0006"]
        self.assertEqual(pc_math["interf_u_baseline_vias"], 77)
        self.assertEqual(pc_math["interf_u_target_max_vias"], 48)
        self.assertEqual(pc_math["interf_u_min_via_reduction"], 29)
        self.assertEqual(pc_math["eight_demo_baseline_vias"], 1192)
        self.assertEqual(pc_math["eight_demo_ten_percent_max_vias"], 1072)
        self.assertEqual(pc_math["eight_demo_min_via_reduction"], 120)

        # KRT 0001 summary
        krt = data["krt_baseline"]
        self.assertEqual(len(krt["boards"]), 21)
        self.assertEqual(krt["total_vias"], 1127)
        self.assertEqual(krt["drc_open_boards"], ["esp_prog", "ulx3s", "watchy"])

        # Item-24 primary cause totals
        causes = data["item24_via_cause_totals_primary"]
        self.assertEqual(causes["signal|th_only"]["hyperroute"], 53)
        self.assertEqual(causes["signal|th_only"]["excess"], 44)
        self.assertEqual(causes["signal|mid_route"]["hyperroute"], 688)
        self.assertEqual(causes["signal|mid_route"]["excess"], 208)

        # Every candidate must have strictly positive HR vias and positive excess over reference.
        cands = data["net_leads"]
        self.assertEqual(len(cands), 98)
        self.assertEqual(sum(c["hr_routed"] is None for c in cands), 45)
        self.assertEqual(sum(not c["reference_drc_clean"] for c in cands), 18)
        for c in cands:
            self.assertGreater(c["hr_vias"], 0)
            self.assertGreater(c["via_excess"], 0)
            self.assertEqual(c["hr_routed"] is None, c["ref_routed"] is None)
            if c["hr_routed"] is not None:
                self.assertFalse(c["hr_routed"].startswith("0/"), c)

        # Look up evidence by board and net, independent of sort order.
        by_key = {(c["board"], c["net"]): c for c in cands}
        self.assertEqual(len(by_key), 98)
        gnd = by_key[("kit-dev-coldfire-xilinx_5213", "GND")]
        self.assertEqual((gnd["hr_routed"], gnd["ref_routed"]), ("122/123", "118/123"))
        self.assertIsNone(by_key[("video", "GND")]["ref_routed"])
        self.assertEqual(by_key[("interf_u", "/MA2")]["candidate_class"], "th_only_even_pair")
        self.assertEqual(by_key[("interf_u", "/MA15")]["candidate_class"], "th_only_odd_pin_switch")
        self.assertEqual(by_key[("pic_programmer", "/CLOCK-RB6")]["candidate_class"], "th_only_odd_pin_switch")
        self.assertEqual(by_key[("kit-dev-coldfire-xilinx_5213", "/UTXD0")]["candidate_class"], "signal_mid_route_trunk")
        self.assertEqual(by_key[("video", "/DQ1")]["candidate_class"], "signal_mid_route_trunk")
        self.assertFalse(by_key[("video", "/DQ1")]["reference_drc_clean"])
        self.assertTrue(by_key[("interf_u", "/MA2")]["reference_drc_clean"])

    def test_extract_candidates_cli_detects_drift_and_generates(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "cand.json")
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(ec.main(["generate", "--out", out]), 0)
            with contextlib.redirect_stdout(buf):
                self.assertEqual(ec.main(["check", "--file", out]), 0)
            with open(out, "a", encoding="utf-8") as f:
                f.write(" ")
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                self.assertEqual(ec.main(["check", "--file", out]), 1)


class FixtureGeneratorTests(unittest.TestCase):
    def test_committed_fixtures_match_generator_and_manifest_hashes(self):
        fdir = os.path.join(PREP, "fixtures")
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            self.assertEqual(mf.main(["check", "--out", fdir]), 0)

        with open(os.path.join(fdir, "manifest.json"), encoding="utf-8") as f:
            man = json.load(f)
        self.assertEqual(len(man["fixtures"]), 6)
        for fix in man["fixtures"]:
            d = os.path.join(fdir, fix["id"])
            for key, fname in (
                ("kicad_pcb", fix["kicad_pcb"]),
                ("kicad_pro", fix["kicad_pro"]),
                ("dsn", fix["dsn"]),
                ("before_ses", fix["before_ses"]),
            ):
                p = os.path.join(d, fname)
                self.assertTrue(os.path.isfile(p), p)
                with open(p, encoding="utf-8") as fh:
                    h = hashlib.sha256(fh.read().encode("utf-8")).hexdigest()
                self.assertEqual(h, fix["sha256"][key], p)
            for scen in fix["scenarios"]:
                p = os.path.join(d, scen["after_ses"])
                self.assertTrue(os.path.isfile(p), p)
                with open(p, encoding="utf-8") as fh:
                    h = hashlib.sha256(fh.read().encode("utf-8")).hexdigest()
                self.assertEqual(h, scen["sha256"], p)

    def test_make_fixtures_cli_detects_missing_or_modified_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(mf.main(["generate", "--out", tmp]), 0)
            os.remove(os.path.join(tmp, "f1_th_only_via_pair", "before.ses"))
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                self.assertEqual(mf.main(["check", "--out", tmp]), 1)
            self.assertIn("missing:", err.getvalue())


class GeometryOracleTests(unittest.TestCase):
    def test_shape_distances_and_transforms(self):
        c1 = oracle.shape_circle(0, 0, 100)
        c2 = oracle.shape_circle(250, 0, 100)
        self.assertAlmostEqual(oracle.dist_shape_shape(c1, c2), 50.0, places=6)

        cap = oracle.shape_capsule(0, 0, 1000, 0, 125)
        r = oracle.shape_rect(400, 300, 600, 500)
        self.assertAlmostEqual(oracle.dist_shape_shape(cap, r), 175.0, places=6)
        self.assertAlmostEqual(oracle.dist_shape_shape(r, cap), 175.0, places=6)
        self.assertAlmostEqual(oracle.dist_shape_shape(c1, r), math.hypot(400, 300) - 100.0, places=5)
        self.assertAlmostEqual(oracle.dist_shape_shape(r, c1), math.hypot(400, 300) - 100.0, places=5)

        r2 = oracle.shape_rect(550, 450, 800, 800)
        self.assertEqual(oracle.dist_shape_shape(r, r2), 0.0)
        r3 = oracle.shape_rect(700, 300, 900, 500)
        self.assertAlmostEqual(oracle.dist_shape_shape(r, r3), 100.0, places=6)

        self.assertTrue(oracle.point_in_polygon(500, 400, r["pts"]))
        self.assertTrue(oracle.point_in_polygon(400, 300, r["pts"]))
        self.assertFalse(oracle.point_in_polygon(399, 300, r["pts"]))

        self.assertAlmostEqual(oracle.dist_point_shape(500, 400, r), 0.0, places=6)
        self.assertAlmostEqual(oracle.dist_point_shape(500, 200, cap), 75.0, places=6)

        # Crossing segments give 0.0 distance.
        ca = oracle.shape_capsule(0, 0, 1000, 1000, 10)
        cb = oracle.shape_capsule(0, 1000, 1000, 0, 10)
        self.assertEqual(oracle.dist_shape_shape(ca, cb), 0.0)

        # Back-side mirror and rotation transforms.
        px, py = oracle._xform_point(100, 0, 1000, 2000, rot_deg=90.0, mirror_x=True)
        self.assertAlmostEqual(px, 1000.0, places=6)
        self.assertAlmostEqual(py, 1900.0, places=6)

    def test_blind_via_span_does_not_connect_unspanned_layer(self):
        board = {
            "layers": ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"],
            "layer_idx": {"F.Cu": 0, "In1.Cu": 1, "In2.Cu": 2, "B.Cu": 3},
            "boundaries": [[(0.0, 0.0), (20000.0, 0.0), (20000.0, 16000.0), (0.0, 16000.0)]],
            "keepouts": [],
            "vias_lib": {},
            "default_width": 250.0,
            "default_clearance": 200.0,
            "pads": [
                {
                    "ref": "S1", "pin": "1", "key": "S1-1", "pos": (4000.0, 8000.0),
                    "copper": [{"layer": 0, "shape": oracle.shape_rect(3500, 7500, 4500, 8500)}],
                    "layers": [0], "net": "N1",
                },
                {
                    "ref": "S2", "pin": "1", "key": "S2-1", "pos": (16000.0, 8000.0),
                    "copper": [{"layer": 3, "shape": oracle.shape_rect(15500, 7500, 16500, 8500)}],
                    "layers": [3], "net": "N1",
                },
            ],
            "nets": {"N1": {"name": "N1", "pads": [0, 1], "width": 250.0, "clearance": 200.0}},
        }
        # Blind via spanning only layers [0, 1] does NOT bridge to B.Cu (layer 3).
        bad_route = {
            "N1": {
                "wires": [
                    {"layer": 0, "width": 250.0, "pts": [(4000.0, 8000.0), (10000.0, 8000.0)]},
                    {"layer": 3, "width": 250.0, "pts": [(10000.0, 8000.0), (16000.0, 8000.0)]},
                ],
                "vias": [
                    {"padstack": "Blind01", "pos": (10000.0, 8000.0), "diameter": 600.0, "drill": 300.0, "layers": [0, 1]},
                ],
            }
        }
        conn = oracle.analyze_net_connectivity(board, "N1", bad_route["N1"])
        self.assertFalse(conn["copper_connected"])
        self.assertEqual(conn["failure_causes"], ["disconnected_layer_bridge"])

        # Through via spanning [0, 1, 2, 3] connects cleanly.
        good_route = {
            "N1": {
                "wires": bad_route["N1"]["wires"],
                "vias": [
                    {"padstack": "Through", "pos": (10000.0, 8000.0), "diameter": 600.0, "drill": 300.0, "layers": [0, 1, 2, 3]},
                ],
            }
        }
        conn_good = oracle.analyze_net_connectivity(board, "N1", good_route["N1"])
        self.assertTrue(conn_good["copper_connected"])

    def test_drc_checks_keepout_edge_width_hole_and_length_improvement(self):
        board = {
            "layers": ["F.Cu", "B.Cu"],
            "layer_idx": {"F.Cu": 0, "B.Cu": 1},
            "boundaries": [[(0.0, 0.0), (20000.0, 0.0), (20000.0, 16000.0), (0.0, 16000.0)]],
            "keepouts": [{"kind": "all", "layer": 0, "shape": oracle.shape_rect(9000, 7000, 11000, 9000)}],
            "vias_lib": {},
            "default_width": 250.0,
            "default_clearance": 200.0,
            "pads": [
                {
                    "ref": "T1", "pin": "1", "key": "T1-1", "pos": (4000.0, 8000.0),
                    "copper": [
                        {"layer": 0, "shape": oracle.shape_circle(4000, 8000, 800)},
                        {"layer": 1, "shape": oracle.shape_circle(4000, 8000, 800)},
                    ],
                    "layers": [0, 1], "net": "N1",
                },
                {
                    "ref": "T2", "pin": "1", "key": "T2-1", "pos": (16000.0, 8000.0),
                    "copper": [
                        {"layer": 0, "shape": oracle.shape_circle(16000, 8000, 800)},
                        {"layer": 1, "shape": oracle.shape_circle(16000, 8000, 800)},
                    ],
                    "layers": [0, 1], "net": "N1",
                },
            ],
            "nets": {"N1": {"name": "N1", "pads": [0, 1], "width": 250.0, "clearance": 200.0}},
        }
        # Legal long detour vs shorter legal detour (length reduction with equal via count = 0).
        r_long = {"N1": {"wires": [{"layer": 0, "width": 250.0, "pts": [(4000, 8000), (4000, 3000), (16000, 3000), (16000, 8000)]}], "vias": []}}
        r_short = {"N1": {"wires": [{"layer": 0, "width": 250.0, "pts": [(4000, 8000), (4000, 5000), (16000, 5000), (16000, 8000)]}], "vias": []}}
        cmp_len = oracle.evaluate_optimization(oracle.analyze_route(board, r_long), oracle.analyze_route(board, r_short))
        self.assertEqual(cmp_len["verdict"], "accept_length_reduction")
        self.assertTrue(cmp_len["genuine_improvement"])
        self.assertEqual(cmp_len["via_delta"], 0)
        self.assertLess(cmp_len["track_mm_delta"], 0.0)

        # Keepout hit, narrow track, via drilled into same-net TH pad, edge clearance, and acute angle.
        r_bad = {
            "N1": {
                "wires": [
                    {"layer": 0, "width": 150.0, "pts": [(4000, 8000), (16000, 8000), (15000, 7500)]},
                    {"layer": 0, "width": 250.0, "pts": [(4000, 8000), (4000, 200)]},
                ],
                "vias": [
                    {"padstack": "V", "pos": (4000.0, 8000.0), "diameter": 600.0, "drill": 300.0, "layers": [0, 1]},
                ],
            }
        }
        rep_bad = oracle.analyze_route(board, r_bad)
        kinds = {v["kind"] for v in rep_bad["violations"]}
        self.assertIn("track_width", kinds)
        self.assertIn("keepout", kinds)
        self.assertIn("edge_clearance", kinds)
        self.assertIn("via_in_th_pad", kinds)
        self.assertGreaterEqual(rep_bad["acute_angles"], 1)

    def test_f3_rejects_subminimum_vias_as_bridges(self):
        fixture = Path(PREP, "fixtures", "f3_signal_trunk_via_pair_4l")
        original = (fixture / "after_good.ses").read_text()
        before = fixture / "before.ses"
        dsn = fixture / (fixture.name + ".dsn")
        for diameter, drill, violations in (
            (600, 590, {"annular_width"}),
            (300, 300, {"annular_width", "via_diameter"}),
            (600, 299, {"drill_diameter"}),
            (600, 400, set()),  # exactly 0.10 mm of copper
        ):
            with self.subTest(diameter=diameter, drill=drill), tempfile.TemporaryDirectory() as tmp:
                ses = Path(tmp, "after.ses")
                ses.write_text(original.replace("_600:300_um", f"_{diameter}:{drill}_um")
                               .replace(" 6000 0 0", f" {diameter * 10} 0 0"))
                result = oracle.evaluate_dsn_ses_pair(dsn, before, ses)
                self.assertEqual({v["kind"] for v in result["after"]["violations"]}, violations)
                self.assertEqual(result["after"]["nets"]["N_SIG"]["copper_connected"], not violations)
                self.assertEqual(result["comparison"]["genuine_improvement"], not violations)

    def test_f3_rejects_zero_via_end_runs_on_both_sides(self):
        spec = next(s for s in mf.fixture_definitions() if s["id"].startswith("f3_"))
        board = oracle.parse_dsn(mf._dsn(spec["id"], spec["layers"], spec["nets"], spec["pads"]))
        for y in (91, 105):
            with self.subTest(y=y):
                path = [(103.5, 98), (103.5, y), (116.5, y), (116.5, 98)]
                routes = {**spec["before"], "N_SIG": {"vias": [], "wires": [("F.Cu", 0.25, path)]}}
                ses = oracle.parse_ses(mf._ses(spec["id"], spec["layers"], routes), board)
                result = oracle.analyze_route(board, ses)
                self.assertEqual(result["vias"], 0)
                self.assertTrue(result["all_copper_connected"])
                self.assertTrue(any({v["net_a"], v["net_b"]} == {"N_SIG", "N_TOP_WALL"}
                                    for v in result["violations"]))

    def test_native_scorer_requires_clean_base_and_complete_before_and_after(self):
        clean = {"violations": 0, "signatures": []}
        dirty = {"violations": 1, "signatures": ["clearance|fixture"]}
        before = {"track_mm": 8, "vias": 2, "drc": clean, "unconnected": 0, "per_net_islands": {"N": 1}}
        after = {**before, "vias": 0}
        for base, prior, candidate, verdict in (
            (dirty, before, after, "reject_invalid_baseline"),
            (clean, {**before, "drc": dirty}, after, "reject_invalid_baseline"),
            (clean, {**before, "unconnected": 1}, {**after, "unconnected": 1}, "reject_invalid_baseline"),
            (clean, {**before, "per_net_islands": {"N": 2}}, after, "reject_invalid_baseline"),
            (clean, before, {**after, "unconnected": 1}, "reject_disconnected"),
            (clean, before, {**after, "per_net_islands": {"N": 2}}, "reject_disconnected"),
            (clean, before, {**after, "per_net_islands": {}}, "reject_disconnected"),
        ):
            with self.subTest(base=base, prior=prior, candidate=candidate):
                result = oracle._native_compare_scored(base, prior, candidate)
                self.assertEqual(result["verdict"], verdict)
                self.assertFalse(result["genuine_improvement"])
                self.assertEqual(result["before_valid"], verdict != "reject_invalid_baseline")

    def test_all_six_committed_fixtures_offline_geometry_oracle(self):
        res = oracle.verify_fixtures(os.path.join(PREP, "fixtures"), run_native=False)
        self.assertEqual(len(res), 6)
        total_scenarios = 0
        for fid, scens in res.items():
            for sid, entry in scens.items():
                total_scenarios += 1
                self.assertTrue(entry["before_valid"], f"{fid}/{sid}: before.ses must be connected & DRC-clean")
                exp = entry["expected"]
                got = entry["geometry"]
                for k in exp:
                    self.assertEqual(got[k], exp[k], f"{fid}/{sid} field {k}: got {got} expected {exp}")
                # Every rejected lower-via-count case must be rejected despite lower_via_count == True.
                if got["lower_via_count"] and not exp["genuine_improvement"]:
                    self.assertFalse(got["genuine_improvement"], f"{fid}/{sid} must reject false via reduction")
        self.assertEqual(total_scenarios, 14)

    def test_oracle_cli_verify_fixtures_and_check_pair(self):
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            self.assertEqual(oracle.main(["verify-fixtures"]), 0)
        parsed = json.loads(buf.getvalue())
        self.assertEqual(len(parsed), 6)

        f1 = os.path.join(PREP, "fixtures", "f1_th_only_via_pair")
        buf2 = io.StringIO()
        with contextlib.redirect_stdout(buf2):
            self.assertEqual(
                oracle.main([
                    "check-pair",
                    "--dsn", os.path.join(f1, "f1_th_only_via_pair.dsn"),
                    "--before", os.path.join(f1, "before.ses"),
                    "--after", os.path.join(f1, "after_bad_deleted_vias.ses"),
                ]),
                0,
            )
        cp = json.loads(buf2.getvalue())["geometry"]
        self.assertTrue(cp["lower_via_count"])
        self.assertTrue(cp["drc_clean"])
        self.assertFalse(cp["connectivity_preserved"])
        self.assertFalse(cp["genuine_improvement"])
        self.assertEqual(cp["verdict"], "reject_disconnected_layer_bridge")


class LiveNativeKiCadOracleTests(unittest.TestCase):
    def setUp(self):
        if not HAVE_KICAD:
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but KiCad (pcbnew + kicad-cli) is not available")
            self.skipTest("KiCad (pcbnew + kicad-cli) not available")

    def test_all_six_fixtures_agree_with_native_kicad_connectivity_and_drc(self):
        res = oracle.verify_fixtures(os.path.join(PREP, "fixtures"), run_native=True)
        self.assertEqual(len(res), 6)
        self.assertEqual(sum(map(len, res.values())), 14)
        for fid, scens in res.items():
            for sid, entry in scens.items():
                self.assertTrue(entry["before_valid"], f"{fid}/{sid}: {entry}")
                nat = entry["native"]
                self.assertEqual(nat["base_drc_violations"], 0, f"{fid}/{sid} base DRC")
                self.assertEqual(nat["before_new_drc"], 0, f"{fid}/{sid} before DRC")
                self.assertEqual(nat["unconnected_before"], 0, f"{fid}/{sid} before unconnected")
                expected = entry["expected"]
                for key in ("via_before", "via_after", "via_delta", "connectivity_preserved",
                            "drc_clean", "genuine_improvement"):
                    self.assertEqual(nat[key], expected[key], f"{fid}/{sid}: {key}: {nat}")
                self.assertEqual(nat["unconnected_after"] == 0, expected["connectivity_preserved"],
                                 f"{fid}/{sid}: {nat}")
                self.assertTrue(entry["oracle_agreement"], f"{fid}/{sid} geometry vs native mismatch: {entry}")


if __name__ == "__main__":
    unittest.main()
