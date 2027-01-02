# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and regression tests for Plan Item 178 demo placement scoring."""
import ast
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
import sys  # noqa: E402
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import demo_placement_score as dps  # noqa: E402
import placement_eval as pe  # noqa: E402


def _make_board(
    *,
    width_mm=60.0,
    height_mm=40.0,
    parts=(),
    with_zone=True,
    with_tracks=True,
    rounded_outline=False,
):
    lines = [
        '(kicad_pcb (version 20241229) (generator "pcbnew")',
        '  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (39 "F.CrtYd" user) (38 "B.CrtYd" user) (44 "Edge.Cuts" user))',
        '  (net 0 "")',
        '  (net 1 "SW")',
        '  (net 2 "GND")',
        '  (net 3 "+3.3V")',
        '  (net 4 "SIG")',
    ]
    if rounded_outline:
        r = 2.0
        w, h = width_mm, height_mm
        k = r * (1.0 - 0.70710678)
        lines.extend([
            f'  (gr_line (start {r} 0) (end {w - r} 0) (stroke (width 0.1)) (layer "Edge.Cuts"))',
            f'  (gr_arc (start {w - r} 0) (mid {w - k:.6f} {k:.6f}) (end {w} {r}) (stroke (width 0.1)) (layer "Edge.Cuts"))',
            f'  (gr_line (start {w} {r}) (end {w} {h - r}) (stroke (width 0.1)) (layer "Edge.Cuts"))',
            f'  (gr_arc (start {w} {h - r}) (mid {w - k:.6f} {h - k:.6f}) (end {w - r} {h}) (stroke (width 0.1)) (layer "Edge.Cuts"))',
            f'  (gr_line (start {w - r} {h}) (end {r} {h}) (stroke (width 0.1)) (layer "Edge.Cuts"))',
            f'  (gr_arc (start {r} {h}) (mid {k:.6f} {h - k:.6f}) (end 0 {h - r}) (stroke (width 0.1)) (layer "Edge.Cuts"))',
            f'  (gr_line (start 0 {h - r}) (end 0 {r}) (stroke (width 0.1)) (layer "Edge.Cuts"))',
            f'  (gr_arc (start 0 {r}) (mid {k:.6f} {k:.6f}) (end {r} 0) (stroke (width 0.1)) (layer "Edge.Cuts"))',
        ])
    else:
        lines.append(f'  (gr_rect (start 0 0) (end {width_mm} {height_mm}) (stroke (width 0.1)) (layer "Edge.Cuts"))')

    net_ids = {"SW": 1, "GND": 2, "+3.3V": 3, "SIG": 4}
    for p in parts:
        ref = p["ref"]
        val = p.get("value", "10k")
        x = p["x"]
        y = p["y"]
        ang = p.get("angle", 0)
        layer = p.get("layer", "F.Cu")
        crtyd = "B.CrtYd" if layer == "B.Cu" else "F.CrtYd"
        locked = " (locked yes)" if p.get("locked") else ""
        hx = p.get("hx", 1.5)
        hy = p.get("hy", 1.0)
        lines.append(f'  (footprint "Pkg"{locked} (layer "{layer}")')
        lines.append(f'    (at {x} {y} {ang})')
        lines.append(f'    (property "Reference" "{ref}")')
        lines.append(f'    (property "Value" "{val}")')
        if p.get("include_crtyd", True):
            lines.append(f'    (fp_rect (start {-hx} {-hy}) (end {hx} {hy}) (layer "{crtyd}"))')
        for idx, (px, py, net_name) in enumerate(p.get("pads", [(-0.8, 0, "SW"), (0.8, 0, "GND")]), 1):
            nid = net_ids[net_name]
            lines.append(
                f'    (pad "{idx}" smd rect (at {px} {py} {ang}) (size 0.8 0.8) (layers "{layer}") (net {nid} "{net_name}"))'
            )
        lines.append("  )")

    if with_tracks:
        lines.append('  (segment (start 10 10) (end 20 10) (width 0.25) (layer "F.Cu") (net 1))')
        lines.append('  (via (at 15 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2))')
    if with_zone:
        lines.append(
            '  (zone (net 2) (net_name "GND") (layer "B.Cu") (hatch edge 0.5)'
            ' (polygon (pts (xy 1 1) (xy 59 1) (xy 59 39) (xy 1 39)))'
            ' (filled_polygon (layer "B.Cu") (pts (xy 2 2) (xy 58 2) (xy 58 38) (xy 2 38))))'
        )
    lines.append(")")
    return "\n".join(lines) + "\n"


def _sample_mixed_parts():
    return [
        {"ref": "U1", "value": "MCU", "x": 15, "y": 15, "locked": True,
         "pads": [(-1, 0, "+3.3V"), (1, 0, "GND"), (0, 1, "SIG")]},
        {"ref": "C1", "value": "100nF", "x": 20, "y": 15,
         "pads": [(-0.8, 0, "+3.3V"), (0.8, 0, "GND")]},
        {"ref": "U4", "value": "BUCK", "x": 38, "y": 15, "locked": True,
         "pads": [(-1, 0, "SW"), (1, 0, "GND")]},
        {"ref": "L1", "value": "4.7uH", "x": 45, "y": 15,
         "pads": [(-0.8, 0, "SW"), (0.8, 0, "+3.3V")]},
        {"ref": "D10", "value": "SCHOTTKY", "x": 42, "y": 22,
         "pads": [(-0.8, 0, "SW"), (0.8, 0, "GND")]},
        {"ref": "R1", "value": "10k", "x": 30, "y": 28, "layer": "B.Cu",
         "pads": [(-0.8, 0, "SIG"), (0.8, 0, "GND")]},
    ]


class ZeroSwigGuardTests(unittest.TestCase):
    def test_no_pcbnew_import(self):
        for name in ("demo_placement_score.py", "placement_eval.py"):
            src = os.path.join(TOOLS, name)
            tree = ast.parse(Path(src).read_text(encoding="utf-8"), filename=src)
            imported = set()
            for node in ast.walk(tree):
                if isinstance(node, ast.Import):
                    for alias in node.names:
                        imported.add(alias.name.split(".")[0])
                elif isinstance(node, ast.ImportFrom) and node.module:
                    imported.add(node.module.split(".")[0])
            self.assertNotIn("pcbnew", imported, f"{name} must not import pcbnew")


class WithheldCoordinateInvarianceTests(unittest.TestCase):
    def test_moving_only_withheld_coords_keeps_prepared_input_and_result_identical(self):
        parts_a = _sample_mixed_parts()
        parts_b = [dict(p) for p in parts_a]
        # Move every unlocked movable part to wildly different coordinates and angles.
        for p in parts_b:
            if not p.get("locked"):
                p["x"] = p["x"] + 9.5
                p["y"] = p["y"] - 6.25
                p["angle"] = (p.get("angle", 0) + 90) % 360

        board_a = _make_board(parts=parts_a, with_zone=True, with_tracks=True)
        board_b = _make_board(parts=parts_b, with_zone=True, with_tracks=True)

        prep_a, _refs_a, meta_a = dps.prepare_withheld_trial_board(board_a, trial_mode="all")
        prep_b, _refs_b, meta_b = dps.prepare_withheld_trial_board(board_b, trial_mode="all")

        # Reference coordinate hash MUST differ; prepared input MUST be byte-for-byte identical!
        self.assertNotEqual(meta_a["source_pcb_sha256"], meta_b["source_pcb_sha256"])
        self.assertNotEqual(meta_a["reference_coords_sha256"], meta_b["reference_coords_sha256"])
        self.assertEqual(meta_a["prepared_input_sha256"], meta_b["prepared_input_sha256"])
        self.assertEqual(prep_a, prep_b)
        self.assertNotIn("(filled_polygon", prep_a)
        self.assertIn("(zone ", prep_a)
        self.assertEqual(meta_a["stripped_segments"], 1)
        self.assertEqual(meta_a["stripped_vias"], 1)

        # If KR_ROUTER is available, verify actual C++ placement result is byte-for-byte identical.
        router = os.environ.get("KR_ROUTER", "").strip()
        if router and os.path.isfile(router):
            res_a = dps.run_hyperroute_place_only(prep_a, router=router, mode="all", weights="inferred", seed=1)
            res_b = dps.run_hyperroute_place_only(prep_b, router=router, mode="all", weights="inferred", seed=1)
            self.assertEqual(res_a["exit_code"], 0)
            self.assertEqual(res_a["placed_pcb_sha256"], res_b["placed_pcb_sha256"])
            self.assertEqual(res_a["placed_pcb_text"], res_b["placed_pcb_text"])
            self.assertEqual(res_a["placer_report"], res_b["placer_report"])


class HardConstraintAndMultichannelTests(unittest.TestCase):
    def test_rounded_arc_outline_and_on_board_classification(self):
        parts = [
            {"ref": "R1", "x": 10, "y": 10},
            {"ref": "R2", "x": 80, "y": 10},
        ]
        pcb = _make_board(width_mm=50, height_mm=30, parts=parts, rounded_outline=True)
        parsed = pe.parse_kicad_pcb(pcb)
        minx, miny, maxx, maxy = parsed.outline_bbox
        self.assertAlmostEqual(minx, 0.0, places=2)
        self.assertAlmostEqual(miny, 0.0, places=2)
        self.assertAlmostEqual(maxx, 50.0, places=2)
        self.assertAlmostEqual(maxy, 30.0, places=2)
        self.assertEqual(dps.classify_native_off_board_refs(pcb), ["R2"])
        on_chk = dps.check_on_board_parts(pcb, refs=["R1", "R2"])
        self.assertFalse(on_chk["ok"])
        self.assertEqual(on_chk["off_board_refs"], ["R2"])

    def test_fixed_parts_fences_courtyard_overlap_and_zones(self):
        parts = [
            {"ref": "U1", "x": 10, "y": 10, "locked": True, "hx": 2.0, "hy": 2.0},
            {"ref": "R1", "x": 20, "y": 10, "hx": 2.0, "hy": 2.0},
            {"ref": "R2", "x": 21, "y": 10, "hx": 2.0, "hy": 2.0},  # overlaps R1 on F.Cu
            {"ref": "R3", "x": 20, "y": 10, "layer": "B.Cu", "hx": 2.0, "hy": 2.0},  # opposite side: legal
            {"ref": "R4", "x": 40, "y": 20, "include_crtyd": False},  # fallback to pad bounds
        ]
        pcb = _make_board(parts=parts, with_zone=True)

        # Courtyard overlap check catches F.Cu overlap and ignores B.Cu part.
        ov = dps.check_courtyard_overlaps(pcb, movable_refs=["R1", "R2", "R3", "R4"])
        self.assertFalse(ov["ok"])
        self.assertEqual(ov["movable_overlap_count"], 1)
        self.assertEqual(ov["movable_overlaps"][0]["part_a"], "R1")
        self.assertEqual(ov["movable_overlaps"][0]["part_b"], "R2")

        # Separate fixed-fixed overlap classification when movable set excludes both.
        ov_fixed = dps.check_courtyard_overlaps(pcb, movable_refs=["R4"])
        self.assertTrue(ov_fixed["ok"])
        self.assertEqual(ov_fixed["fixed_fixed_overlap_count"], 1)

        # Fixed parts check detects moved fixed part and passes when unchanged.
        self.assertTrue(dps.check_fixed_parts(pcb, pcb, ["U1"])["ok"])
        moved_pcb = pcb.replace("(at 10 10 0)", "(at 12 10 0)", 1)
        drift = dps.check_fixed_parts(pcb, moved_pcb, ["U1"])
        self.assertFalse(drift["ok"])
        self.assertEqual(drift["drift_count"], 1)

        # Hard fence checks both pass and intrusion failure.
        fp_ok = {"schema_version": 1, "blocks": [
            {"name": "b1", "refs": ["U1"], "hard_fence_mm": {"x0": 5, "y0": 5, "x1": 15, "y1": 15}}
        ]}
        self.assertTrue(dps.check_floorplan_fences(pcb, fp_ok)["ok"])
        fp_bad = {"schema_version": 1, "blocks": [
            {"name": "b1", "refs": ["R1"], "hard_fence_mm": {"x0": 5, "y0": 5, "x1": 15, "y1": 15}}
        ]}
        bad_f = dps.check_floorplan_fences(pcb, fp_bad)
        self.assertFalse(bad_f["ok"])
        self.assertEqual(bad_f["violations"][0]["reason"], "outside_hard_fence")

        # Zone preservation check catches dropped zone.
        self.assertTrue(dps.check_zones_preserved(pcb, pcb)["ok"])
        no_zone_pcb = _make_board(parts=parts, with_zone=False)
        z_chk = dps.check_zones_preserved(pcb, no_zone_pcb)
        self.assertFalse(z_chk["ok"])
        self.assertEqual(z_chk["source_zone_count"], 1)
        self.assertEqual(z_chk["candidate_zone_count"], 0)

        # hard_fence_um (DSN Y-up negative coords) and missing part in fence check.
        fp_um_ok = {"schema_version": 1, "blocks": [
            {"name": "b1", "refs": ["U1"], "hard_fence_um": {"x0": 5000, "y0": -15000, "x1": 15000, "y1": -5000}}
        ]}
        self.assertTrue(dps.check_floorplan_fences(pcb, fp_um_ok)["ok"])
        fp_um = {"schema_version": 1, "blocks": [
            {"name": "b1", "refs": ["U1", "NO_SUCH"], "hard_fence_um": {"x0": 5000, "y0": 5000, "x1": 15000, "y1": 15000}}
        ]}
        um_chk = dps.check_floorplan_fences(pcb, fp_um)
        self.assertFalse(um_chk["ok"])
        self.assertEqual(um_chk["violations"][0]["reason"], "missing_part")

        # fp_poly and fp_circle courtyards + padless footprint fallback.
        poly_pcb = (
            '(kicad_pcb (version 20241229) (generator "pcbnew")'
            ' (layers (0 "F.Cu" signal) (39 "F.CrtYd" user) (44 "Edge.Cuts" user))'
            ' (gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts"))'
            ' (footprint "P1" (layer "F.Cu") (at 10 10) (property "Reference" "M1")'
            '   (fp_poly (pts (xy -2 -1) (xy 2 -1) (xy 2 1) (xy -2 1)) (layer "F.CrtYd")))'
            ' (footprint "P2" (layer "F.Cu") (at 20 10) (property "Reference" "M2")'
            '   (fp_circle (center 0 0) (end 1.5 0) (layer "F.CrtYd")))'
            ' (footprint "P3" (layer "F.Cu") (at 30 10) (property "Reference" "M3")))'
        )
        boxes = dps.extract_courtyard_boxes(poly_pcb)
        self.assertEqual(sorted(boxes.keys()), ["M1", "M2", "M3"])
        self.assertAlmostEqual(boxes["M1"][1][2] - boxes["M1"][1][0], 4.0, places=3)
        self.assertAlmostEqual(boxes["M2"][1][2] - boxes["M2"][1][0], 3.0, places=3)
        self.assertAlmostEqual(boxes["M3"][1][2] - boxes["M3"][1][0], 1.0, places=3)

        # Item 299: a part without a courtyard uses its pads. A saved pad angle includes
        # the footprint angle, so the pad size turns with it.
        for angle, width, height in ((0, 4.0, 1.5), (90, 1.5, 4.0), (45, 3.889, 3.889)):
            pad_pcb = (
                '(kicad_pcb (version 20241229) (generator "pcbnew")'
                ' (layers (0 "F.Cu" signal) (44 "Edge.Cuts" user))'
                f' (footprint "H" (layer "F.Cu") (at 10 10 {angle}) (property "Reference" "H1")'
                f'   (pad "" np_thru_hole oval (at 0 0 {angle}) (size 4 1.5) (drill oval 4 1.5) (layers "*.Cu"))))'
            )
            box = dps.extract_courtyard_boxes(pad_pcb)["H1"][1]
            self.assertAlmostEqual(box[2] - box[0], width, places=3)
            self.assertAlmostEqual(box[3] - box[1], height, places=3)

        # Invalid trial_mode raises ValueError.
        with self.assertRaises(ValueError):
            dps.select_trial_movable_refs(pcb, trial_mode="invalid_mode")

    def test_multichannel_19_off_board_parts_accounting_and_bar(self):
        parts = []
        # 20 on-board parts
        for i in range(1, 21):
            parts.append({"ref": f"R{i}", "x": 5 + (i % 5) * 10, "y": 5 + (i // 5) * 8})
        # 19 off-board parts (matching multichannel_mixer's 19 off-board strip parts)
        for i in range(1, 20):
            parts.append({"ref": f"C{i}", "x": 85 + (i % 5) * 5, "y": 5 + (i // 5) * 5})
        pcb = _make_board(width_mm=60, height_mm=40, parts=parts)

        native = dps.select_trial_movable_refs(pcb, trial_mode="native_missing")
        self.assertEqual(len(native["native_off_board_refs"]), 19)
        self.assertEqual(len(native["movable_refs"]), 19)
        self.assertEqual(len(native["fixed_refs"]), 20)

        synth = dps.select_trial_movable_refs(pcb, trial_mode="synthetic_missing", fraction_step=10)
        self.assertEqual(len(synth["native_off_board_refs"]), 19)
        self.assertEqual(len(synth["synthetic_removed_refs"]), 2)
        self.assertEqual(len(synth["movable_refs"]), 21)

        # Item 46 multichannel bar: 195 routed bar pass & miss.
        ctrl = {"ok": True, "routed": 160, "track_mm": 1000.0, "new_drc_violations": 0}
        pass_r = {"ok": True, "routed": 196, "track_mm": 1050.0, "new_drc_violations": 0}
        miss_r = {"ok": True, "routed": 182, "track_mm": 1050.0, "new_drc_violations": 0}
        b_pass = dps.evaluate_item46_missing_bars("multichannel_mixer-unrouted", "native_missing", True, pass_r, ctrl)
        b_miss = dps.evaluate_item46_missing_bars("multichannel_mixer-unrouted", "native_missing", True, miss_r, ctrl)
        self.assertTrue(b_pass["passed"])
        self.assertFalse(b_miss["passed"])
        self.assertTrue(any("195" in m for m in b_miss["misses"]))


class Item47MetricsCorrelationAndLockTests(unittest.TestCase):
    def test_power_loop_decoupling_and_item47_comparison(self):
        labels = {
            "regions": {
                "boost": ["power", "U4 L1 D10"],
                "mcu": ["digital", "U1"],
            },
            "nets": {
                "SW": "switching_node",
                "+3.3V": "power_rail",
                "GND": "ground_rail",
            },
        }
        tight_parts = _sample_mixed_parts()
        loose_parts = [dict(p) for p in tight_parts]
        for p in loose_parts:
            if p["ref"] == "C1":
                p["x"], p["y"] = 50, 35
            if p["ref"] == "D10":
                p["x"], p["y"] = 55, 35
        pcb_tight = _make_board(parts=tight_parts)
        pcb_loose = _make_board(parts=loose_parts)

        lp_tight = dps.compute_power_loop_area_mm2(pcb_tight, labels)
        lp_loose = dps.compute_power_loop_area_mm2(pcb_loose, labels)
        self.assertLess(lp_tight["mean_hull_area_mm2"], lp_loose["mean_hull_area_mm2"])

        dc_tight = dps.compute_digital_decoupling_distance_mm(pcb_tight, labels)
        dc_loose = dps.compute_digital_decoupling_distance_mm(pcb_loose, labels)
        self.assertLess(dc_tight["mean_distance_mm"], dc_loose["mean_distance_mm"])

        # C1 is near the power IC U7. The label file does not call U7 digital.
        power_ic = {"ref": "U7", "x": 50, "y": 33, "pads": [(-2, 0, "+3.3V")] + [(i, 0, "GND") for i in range(5)]}
        board = _make_board(parts=loose_parts + [power_ic])
        for measure, ic in ((dps.compute_digital_decoupling_distance_mm, "U1"),
                            (dps.compute_all_ic_decoupling_distance_mm, "U7")):
            self.assertEqual([(c["cap"], c["ic"]) for c in measure(board, labels)["caps"]], [("C1", ic)])

        u_cand = {"power_loop": lp_loose, "decoupling": dc_loose,
                  "route": {"routed": 20, "new_drc_violations": 0}, "checks": {"all_legal": True}}
        i_cand = {"power_loop": lp_tight, "decoupling": dc_tight,
                  "route": {"routed": 20, "new_drc_violations": 0}, "checks": {"all_legal": True}}
        cmp_ok = dps.evaluate_item47_weight_comparison(u_cand, i_cand)
        self.assertTrue(cmp_ok["passed"])

        i_bad = {"power_loop": lp_loose, "decoupling": dc_loose,
                 "route": {"ok": False, "routed": 18, "new_drc_violations": 1}, "checks": {"all_legal": False}}
        cmp_bad = dps.evaluate_item47_weight_comparison(u_cand, i_bad)
        self.assertFalse(cmp_bad["passed"])
        self.assertIn("inferred_routing_failed", cmp_bad["misses"])
        self.assertGreaterEqual(len(cmp_bad["misses"]), 5)

        # Point-in-polygon and bounding-box fallback checks.
        self.assertFalse(dps.point_in_polygon((0, 0), [(0, 0), (1, 1)]))
        self.assertTrue(dps.point_in_polygon((0, 0), [(0, 0), (10, 0), (10, 10), (0, 10)]))
        self.assertFalse(dps.point_in_polygon((20, 20), [(0, 0), (10, 0), (10, 10), (0, 10)]))

        # Single-anchor power loop expansion (when a power region has 1 anchor ref).
        single_labels = {"regions": {"reg1": ["power", "U4"]}, "nets": {"SW": "switching_node"}}
        lp_single = dps.compute_power_loop_area_mm2(pcb_tight, single_labels)
        self.assertGreaterEqual(lp_single["region_count"], 2)

    def test_correlation_and_rank_inversions(self):
        self.assertAlmostEqual(dps.spearman_rank_correlation([1, 2, 3, 4], [10, 20, 30, 40]), 1.0)
        self.assertAlmostEqual(dps.spearman_rank_correlation([1, 2, 3, 4], [40, 30, 20, 10]), -1.0)
        self.assertIsNone(dps.spearman_rank_correlation([1], [2]))
        cands = [
            {"candidate_id": "s1", "placer_summary": {"final_objective": 10.0, "final_weighted_hpwl_mm": 50.0},
             "route": {"ok": True, "routed": 95, "vias": 10, "track_mm": 500.0, "new_drc_violations": 0}},
            {"candidate_id": "s2", "placer_summary": {"final_objective": 20.0, "final_weighted_hpwl_mm": 70.0},
             "route": {"ok": True, "routed": 100, "vias": 8, "track_mm": 450.0, "new_drc_violations": 0}},
        ]
        corr = dps.compute_candidate_correlation(cands)
        self.assertEqual(corr["rank_inversion_count"], 1)

    def test_serial_route_lock_exclusive_and_released_on_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            lock = os.path.join(tmp, "route.lock")
            with dps.serial_route_lock(lock):
                self.assertTrue(os.path.exists(lock))
                with self.assertRaises(FileExistsError):
                    with dps.serial_route_lock(lock):
                        pass
            self.assertFalse(os.path.exists(lock))
            try:
                with dps.serial_route_lock(lock):
                    raise RuntimeError("boom")
            except RuntimeError:
                pass
            self.assertFalse(os.path.exists(lock))

    def test_synthetic_end_to_end_report_and_ledger_schema(self):
        parts = _sample_mixed_parts() + [
            {"ref": "C99", "value": "100nF", "x": 85, "y": 15,
             "pads": [(-0.8, 0, "+3.3V"), (0.8, 0, "GND")]},
        ]
        pcb = _make_board(parts=parts)
        with tempfile.TemporaryDirectory() as tmp:
            bpath = Path(tmp) / "multichannel_mixer-unrouted.kicad_pcb"
            bpath.write_text(pcb, encoding="utf-8")
            fake_place = {
                "exit_code": 0,
                "stdout": "ok",
                "stderr": "",
                "placed_pcb_text": pcb,
                "placed_pcb_sha256": dps.sha256_text(pcb),
                "placer_report": {
                    "ok": True,
                    "movable_parts": 4,
                    "placed_parts": 4,
                    "unplaced_parts": [],
                    "initial_weighted_hpwl_um": 50000.0,
                    "final_weighted_hpwl_um": 30000.0,
                    "initial_objective": 100.0,
                    "final_objective": 55.0,
                    "legality": {
                        "ok": False,
                        "violations": [
                            {"kind": "out_of_bounds", "part_a": "U1", "part_b": "", "detail": "pre-existing fixed overhang"}
                        ],
                    },
                },
            }
            fake_route = {
                "ok": True,
                "error": "",
                "routed": 195,
                "connections": 200,
                "off_board_connections": 0,
                "total_connections_incl_off_board": 200,
                "unconnected": 5,
                "routed_pct": 97.5,
                "vias": 4,
                "tracks": 25,
                "track_mm": 200.0,
                "expansions": 10000,
                "new_drc_violations": 0,
                "new_drc_types": {},
                "baseline_drc_violations": 0,
                "routed_drc_violations": 0,
                "refill_used": True,
                "router_off_board_agrees": True,
            }
            out_dir = Path(tmp) / "out"
            with mock.patch.object(dps.bench, "demo_boards", return_value=[str(bpath)]), \
                 mock.patch.object(dps, "run_hyperroute_place_only", return_value=fake_place), \
                 mock.patch.object(dps, "route_candidate_identical_rules", return_value=fake_route):
                rc = dps.main([
                    "--router", str(bpath),
                    "--out-dir", str(out_dir),
                    "--seeds", "1,2",
                    "--place-workers", "2",
                    "--boards", "multichannel_mixer-unrouted",
                ])
            self.assertEqual(rc, 0)
            res = json.loads((out_dir / "results.json").read_text(encoding="utf-8"))
            self.assertEqual(res["schema_version"], 1)
            self.assertEqual(res["boards_evaluated"], 1)
            self.assertIn("native_missing", res["boards"][0]["trials"])
            md = (out_dir / "README.md").read_text(encoding="utf-8")
            self.assertIn("Prepared input SHA-256", md)
            self.assertIn("Withheld reference SHA-256", md)

    def test_place_decoupling_option_and_parallel_routes(self):
        pcb = _make_board(parts=_sample_mixed_parts())
        rule = {"released": False, "capacitors": [], "skipped": [], "pins_without_capacitor": []}
        for value, workers in (("on", 3), (None, 1)):
            commands, routed = [], []

            def _fake_run_hidden(cmd, **_kw):
                commands.append(cmd)
                Path(cmd[cmd.index("--pcb-out") + 1]).write_text(pcb, encoding="utf-8")
                report = {"ok": True, "legality": {"ok": True, "violations": []}}
                if value:
                    report["decoupling"] = rule
                Path(cmd[cmd.index("--place-report") + 1]).write_text(json.dumps(report), encoding="utf-8")
                return mock.Mock(returncode=0, stdout="", stderr="")

            def _fake_run(in_pcb, _out, _router, router_args, **_kw):
                routed.append((Path(in_pcb).stem, router_args))
                clean_drc = {
                    "kicad_version": "10.0.9",
                    "coordinate_units": "mm",
                    "included_severities": ["error", "warning"],
                    "violations": [],
                    "unconnected_items": [],
                }
                # The number of tracks identifies the board of this result.
                return {
                    "score": {"routed": 1, "connections": 1},
                    "copper": {"tracks": len(Path(in_pcb).stem)},
                    "new_violations": [],
                    "drc": {"physical_report": clean_drc},
                    "unrouted_baseline": {"physical_report": clean_drc},
                }

            with tempfile.TemporaryDirectory() as tmp:
                boards = [Path(tmp) / f"{name}.kicad_pcb" for name in ("video", "ecc83-pp")]
                for board in boards:
                    board.write_text(pcb, encoding="utf-8")
                with mock.patch.object(dps.bench, "demo_boards", return_value=[str(b) for b in boards]), \
                     mock.patch.object(dps.rt, "run_hidden", side_effect=_fake_run_hidden), \
                     mock.patch.object(dps.rt, "run", side_effect=_fake_run):
                    payload = dps.run_all_demos(router=str(boards[0]), seeds=(1,), route_workers=workers,
                                                router_args=["--threads", "1"], place_decoupling=value)
            self.assertTrue(commands)
            for cmd in commands:
                self.assertEqual("--place-decoupling" in cmd, value is not None)
                if value:
                    self.assertEqual(cmd[cmd.index("--place-decoupling") + 1], value)
            self.assertEqual(len(routed), len(set(name for name, _ in routed)))
            self.assertTrue(all(args == ["--threads", "1"] for _, args in routed))
            for board in payload["boards"]:
                stem = board["board"]
                self.assertEqual(board["control"]["route"]["tracks"], len(f"{stem}_control"))
                for trial in board["trials"].values():
                    for cand in trial["candidates"].values():
                        self.assertEqual(cand["route"]["tracks"], len(f"{stem}_{cand['candidate_id']}"))
                        self.assertEqual(cand.get("decoupling_rule"), rule if value else None)

    def test_wrappers_with_mocked_subprocesses(self):
        pcb = _make_board(parts=_sample_mixed_parts())
        with tempfile.TemporaryDirectory() as tmp:
            fake_router = Path(tmp) / "hyperroute"
            fake_router.write_text("stub", encoding="utf-8")
            src_board = Path(tmp) / "board.kicad_pcb"
            src_board.write_text(pcb, encoding="utf-8")

            def _fake_run_hidden(cmd, **_kw):
                out_pcb = cmd[cmd.index("--pcb-out") + 1]
                rep = cmd[cmd.index("--place-report") + 1]
                Path(out_pcb).write_text(pcb, encoding="utf-8")
                Path(rep).write_text(json.dumps({"ok": True, "legality": {"ok": True, "violations": []}}), encoding="utf-8")
                return mock.Mock(returncode=0, stdout="place-only ok", stderr="")

            with mock.patch.object(dps.rt, "run_hidden", side_effect=_fake_run_hidden):
                pr = dps.run_hyperroute_place_only(
                    pcb,
                    router=str(fake_router),
                    mode="all",
                    weights="uniform",
                    seed=2,
                    source_board_path=str(src_board),
                    floorplan_dict={"schema_version": 1, "blocks": []},
                )
            self.assertEqual(pr["exit_code"], 0)
            self.assertTrue(pr["placer_report"]["ok"])

            with self.assertRaises(pe.PlacementEvalError):
                dps.run_hyperroute_place_only(pcb, router=os.path.join(tmp, "missing_bin"), mode="all")

            clean_drc = {
                "kicad_version": "10.0.9",
                "coordinate_units": "mm",
                "included_severities": ["error", "warning"],
                "violations": [],
                "unconnected_items": [],
            }
            fake_rt_row = {
                "score": {"routed": 10, "connections": 10, "off_board": 2, "unconnected": 0},
                "copper": {"vias": 1, "tracks": 12, "track_mm": 45.6},
                "new_violations": [],
                "drc": {"physical_report": clean_drc},
                "unrouted_baseline": {"physical_report": clean_drc},
                "router": {"expansions": 1234},
                "baseline_drc_count": 0,
                "routed_drc_count": 0,
                "off_board": {"router_agrees": True},
            }
            with mock.patch.object(dps.rt, "run", return_value=fake_rt_row):
                rr = dps.route_candidate_identical_rules(
                    pcb, board_name="sample", source_board_path=str(src_board), router=str(fake_router)
                )
            self.assertTrue(rr["ok"])
            self.assertEqual(rr["routed"], 10)
            self.assertEqual(rr["total_connections_incl_off_board"], 12)
            self.assertTrue(rr["refill_used"])

    def test_filed_eight_demo_ledger_if_present(self):
        sweep_dir = Path(ROOT) / "bench" / "sweeps" / "2026-12-20_item178-demo-placement"
        res_path = sweep_dir / "results.json"
        md_path = sweep_dir / "README.md"
        if not res_path.is_file():
            self.skipTest("item 178 sweep ledger not generated yet")
        raw_json = res_path.read_text(encoding="utf-8")
        md_text = md_path.read_text(encoding="utf-8")
        for forbidden in ("C:\\Users\\", "C:/Users/", "/home/", "/Users/"):
            self.assertNotIn(forbidden, raw_json)
            self.assertNotIn(forbidden, md_text)
        data = json.loads(raw_json)
        self.assertEqual(data["schema_version"], 1)
        self.assertEqual(data["item"], 178)
        self.assertEqual(data["boards_evaluated"], 8)
        names = [b["board"] for b in data["boards"]]
        self.assertIn("multichannel_mixer-unrouted", names)
        mc = next(b for b in data["boards"] if b["board"] == "multichannel_mixer-unrouted")
        self.assertEqual(mc["native_off_board_count"], 19)
        self.assertIn("native_missing", mc["trials"])
        for b in data["boards"]:
            self.assertIn("synthetic_missing", b["trials"])
            self.assertIn("all", b["trials"])
            for tr in b["trials"].values():
                pm = tr["preparation"]
                self.assertEqual(len(pm["prepared_input_sha256"]), 64)
                self.assertEqual(len(pm["reference_coords_sha256"]), 64)
                self.assertNotEqual(pm["prepared_input_sha256"], pm["reference_coords_sha256"])
                self.assertIn("item47_comparison", tr)
                self.assertIn("score_correlation", tr)
        self.assertIn("no wall-clock speed claims", md_text.lower())
        self.assertIn("Hard Constraints and KiCad 10.0.9 Verification Checks", md_text)
        self.assertIn("Uniform vs Inferred Weights", md_text)
        self.assertIn("Smooth Score Correlation", md_text)


if __name__ == "__main__":
    unittest.main()
