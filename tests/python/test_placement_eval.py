# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline unit tests and live KiCad 10 + HyperRoute tests for tools/placement_eval.py (Plan item 61)."""
import ast
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import placement_eval as pe  # noqa: E402


KICAD7_SAMPLE = """(kicad_pcb (version 20221018) (generator pcbnew)
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "SIG_A")
  (net 2 "GND")
  (gr_rect (start 0 0) (end 30 20) (stroke (width 0.1)) (layer "Edge.Cuts"))
  (footprint "R_0805" locked (layer "F.Cu")
    (at 10 10 90)
    (fp_text reference "R_LOCK" (at 0 -1.5))
    (pad "1" smd rect (at -1 0 90) (size 1.0 0.8) (layers "F.Cu") (net 1 "SIG_A"))
    (pad "2" smd rect (at 1 0 90) (size 1.0 0.8) (layers "F.Cu") (net 2 "GND"))
  )
  (footprint "R_0805" (layer "F.Cu")
    (at 20 10)
    (fp_text reference "R_FREE" (at 0 -1.5))
    (pad "1" smd rect (at -1 0) (size 1.0 0.8) (layers "F.Cu") (net 1 "SIG_A"))
    (pad "2" smd oval (at 1 0 45) (size 1.2 0.8) (layers "F.Cu") (net 2 "GND"))
    (pad "" np_thru_hole circle (at 0 2) (size 1.0 1.0) (drill 1.0) (layers "*.Cu"))
  )
  (segment (start 10 11) (end 19 10) (width 0.25) (layer "F.Cu") (net 1))
  (via (at 15 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2))
)
"""


def _live_env():
    router = os.environ.get("KR_ROUTER", "").strip()
    kicad_cli = shutil.which("kicad-cli")
    require = os.environ.get("KR_REQUIRE_LIVE", "").strip() == "1"
    return router, kicad_cli, require


class ZeroSwigGuardTests(unittest.TestCase):
    def test_no_pcbnew_import_in_module_source(self):
        src_path = os.path.join(TOOLS, "placement_eval.py")
        with open(src_path, encoding="utf-8") as f:
            tree = ast.parse(f.read(), filename=src_path)
        imported = set()
        for node in ast.walk(tree):
            if isinstance(node, ast.Import):
                for alias in node.names:
                    imported.add(alias.name.split(".")[0])
            elif isinstance(node, ast.ImportFrom) and node.module:
                imported.add(node.module.split(".")[0])
        self.assertNotIn("pcbnew", imported)


class SExprAndPoseTransformerTests(unittest.TestCase):
    def test_sexpr_errors_and_comments(self):
        roots = pe.parse_sexpr_spans('# comment\n(kicad_pcb (note "a\\"b\\nc"))\n')
        self.assertEqual(len(roots), 1)
        self.assertEqual(roots[0].find("note").atom_at(1), 'a"b\nc')
        with self.assertRaises(pe.PlacementEvalError):
            pe.parse_sexpr_spans("(a (b)")
        with self.assertRaises(pe.PlacementEvalError):
            pe.parse_sexpr_spans("(a))")
        with self.assertRaises(pe.PlacementEvalError):
            pe.parse_kicad_pcb("(other 1 2)")
        with self.assertRaises(pe.PlacementEvalError):
            pe._apply_span_edits("abcdef", [(1, 4, "X"), (3, 5, "Y")])

    def test_kicad_rotate_point_all_angles(self):
        self.assertEqual(pe.kicad_rotate_point(2.0, 1.0, 0.0), (2.0, 1.0))
        self.assertEqual(pe.kicad_rotate_point(2.0, 1.0, 90.0), (1.0, -2.0))
        self.assertEqual(pe.kicad_rotate_point(2.0, 1.0, 180.0), (-2.0, -1.0))
        self.assertEqual(pe.kicad_rotate_point(2.0, 1.0, 270.0), (-1.0, 2.0))
        rx, ry = pe.kicad_rotate_point(1.0, 0.0, 45.0)
        self.assertAlmostEqual(rx, 0.70710678, places=5)
        self.assertAlmostEqual(ry, -0.70710678, places=5)

    def test_critical_pin_distance_uses_rotated_pads_and_the_same_net(self):
        board = pe.parse_kicad_pcb(KICAD7_SAMPLE)
        row = dict(ref="R_LOCK", part_pin="1", target="R_FREE", pin="1", net="SIG_A")
        self.assertAlmostEqual(pe.critical_pin_distances_mm(board, [row])[0], 82 ** 0.5)
        escaped = pe.parse_kicad_pcb(KICAD7_SAMPLE.replace("SIG_A", "/CLK{slash}IN"))
        self.assertAlmostEqual(pe.critical_pin_distances_mm(escaped, [dict(row, net="/CLK{slash}IN")])[0], 82 ** 0.5)
        with self.assertRaises(pe.PlacementEvalError):
            pe.critical_pin_distances_mm(board, [dict(row, pin="2")])

    def test_kicad7_bare_locked_and_pad_rotation(self):
        board = pe.parse_kicad_pcb(KICAD7_SAMPLE)
        self.assertTrue(board.footprints_by_ref["R_LOCK"].locked)
        self.assertFalse(board.footprints_by_ref["R_FREE"].locked)
        self.assertFalse(board.uses_kicad10_named_nets)
        self.assertEqual(board.outline_bbox, (0.0, 0.0, 30.0, 20.0))

        # Refusal on bare-locked footprint
        ref = pe.transform_footprint_pose(KICAD7_SAMPLE, "R_LOCK", angle_deg=180.0)
        self.assertFalse(ref["ok"])
        self.assertTrue(ref["refused"])
        self.assertEqual(ref["reason"], "footprint_locked")
        self.assertEqual(ref["pcb_text"], KICAD7_SAMPLE)

        # Missing footprint refusal
        miss = pe.transform_footprint_pose(KICAD7_SAMPLE, "NO_SUCH_REF", angle_deg=90.0)
        self.assertFalse(miss["ok"])
        self.assertEqual(miss["reason"], "footprint_not_found")

        # Valid rotation on unlocked footprint updates footprint + pad absolute angles losslessly
        ok = pe.transform_footprint_pose(KICAD7_SAMPLE, "R_FREE", x_mm=22.0, y_mm=12.0, delta_angle_deg=90.0)
        self.assertTrue(ok["ok"])
        self.assertFalse(ok["refused"])
        self.assertEqual(ok["new_pose"], {"x_mm": 22.0, "y_mm": 12.0, "angle_deg": 90.0})
        self.assertEqual(ok["affected_nets"], ["GND", "SIG_A"])
        parsed = pe.parse_kicad_pcb(ok["pcb_text"])
        rf = parsed.footprints_by_ref["R_FREE"]
        self.assertEqual((rf.x_mm, rf.y_mm, rf.angle_deg), (22.0, 12.0, 90.0))
        self.assertEqual(rf.pads[0].pad_angle_deg, 90.0)
        self.assertEqual(rf.pads[1].pad_angle_deg, 135.0)
        self.assertAlmostEqual(rf.pads[0].board_x_mm, 22.0, places=4)
        self.assertAlmostEqual(rf.pads[0].board_y_mm, 13.0, places=4)

        with self.assertRaises(pe.PlacementEvalError):
            pe.transform_footprint_pose(KICAD7_SAMPLE, "R_FREE", angle_deg=90.0, delta_angle_deg=90.0)

    def test_kicad10_locked_yes_and_atomic_batch_moves(self):
        fix_locked = pe.build_led_matrix_fixture(target_locked=True)
        res = pe.transform_footprint_pose(fix_locked["pcb_text"], "D2", angle_deg=180.0)
        self.assertFalse(res["ok"])
        self.assertEqual(res["reason"], "footprint_locked")
        self.assertEqual(res["pcb_text"], fix_locked["pcb_text"])

        # Batch refusal when one ref is locked leaves everything untouched
        batch_ref = pe.apply_placement_moves(
            KICAD7_SAMPLE,
            [{"ref": "R_FREE", "x_mm": 25.0}, {"ref": "R_LOCK", "x_mm": 12.0}],
        )
        self.assertFalse(batch_ref["ok"])
        self.assertEqual(batch_ref["reason"], "footprint_locked")
        self.assertEqual(batch_ref["locked_refs"], ["R_LOCK"])
        self.assertEqual(batch_ref["pcb_text"], KICAD7_SAMPLE)

        batch_miss = pe.apply_placement_moves(KICAD7_SAMPLE, [{"ref": "MISSING", "x_mm": 5.0}])
        self.assertFalse(batch_miss["ok"])
        self.assertEqual(batch_miss["reason"], "footprint_not_found")

        # (locked no) is explicitly unlocked
        pcb_unlocked = fix_locked["pcb_text"].replace("(locked yes)", "(locked no)", 1)
        b = pe.parse_kicad_pcb(pcb_unlocked)
        self.assertFalse(b.footprints_by_ref["U1"].locked)

    def test_reference_free_board_zero_leakage(self):
        brief = pe.build_mixed_signal_brief()
        staged_a, meta_a = pe.build_reference_free_board(brief["pcb_text"])
        self.assertTrue(meta_a["reference_free"])
        self.assertEqual(meta_a["stripped_segments"], 1)
        self.assertEqual(meta_a["fixed_refs"], ["J_ANA", "J_DIG", "J_PWR"])
        self.assertEqual(len(meta_a["movable_refs"]), 12)

        # Wildly scramble all movable coordinates & angles before reference-free preparation:
        # staged output must be BYTE-IDENTICAL, proving zero designer-coordinate leakage!
        scrambled = pe.apply_placement_moves(
            brief["pcb_text"],
            [
                {"ref": ref, "x_mm": 15.0 + (i * 3.7) % 35.0, "y_mm": 15.0 + (i * 5.3) % 20.0, "angle_deg": (i * 90) % 360}
                for i, ref in enumerate(meta_a["movable_refs"])
            ],
        )
        self.assertTrue(scrambled["ok"])
        staged_b, _meta_b = pe.build_reference_free_board(scrambled["pcb_text"])
        self.assertEqual(staged_a, staged_b)

        # Verify all movable footprints sit strictly outside Edge.Cuts and copper is stripped
        sb = pe.parse_kicad_pcb(staged_a)
        self.assertEqual(len(sb.segments), 0)
        self.assertEqual(len(sb.vias), 0)
        max_x = sb.outline_bbox[2]
        for ref in meta_a["movable_refs"]:
            fp = sb.footprints_by_ref[ref]
            self.assertGreater(fp.x_mm, max_x)
            self.assertEqual(fp.angle_deg, 0.0)


def _pour_and_keepout():
    parts = [{"ref": ref, "x_mm": x, "y_mm": 10,
              "pads": [("1", "smd", "rect", 0, 0, 1, 1, None, "SIG")]}
             for ref, x in (("R1", 4), ("R2", 26))]
    text = pe._make_kicad10_pcb("zones", 30, 20, parts)
    return text.rstrip()[:-1] + """
    (zone (net "GND") (layer "B.Cu") (hatch edge 0.5)
        (connect_pads (clearance 0.3)) (min_thickness 0.2) (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))
        (polygon (pts (xy 11 11) (xy 39 11) (xy 39 29) (xy 11 29))))
    (zone (net "") (layer "F.Cu") (hatch edge 0.5)
        (keepout (tracks not_allowed) (vias not_allowed) (pads allowed)
                 (copperpour allowed) (footprints allowed))
        (polygon (pts (xy 22 17) (xy 28 17) (xy 28 23) (xy 22 23))))
    )"""


class DsnSesBridgeAndConnectivityTests(unittest.TestCase):
    def test_pour_and_keepout(self):
        text = _pour_and_keepout()
        dsn = pe.export_kicad_pcb_to_dsn(text)
        self.assertIn("(plane GND (polygon B.Cu 0  11000 -11000", dsn)
        self.assertIn("(net GND)", dsn)
        self.assertIn('(keepout "" (polygon F.Cu 0  22000 -17000', dsn)
        self.assertNotIn("(plane GND (polygon F.Cu", dsn)
        with self.assertRaisesRegex(pe.PlacementEvalError, "three different"):
            pe.export_kicad_pcb_to_dsn(text.replace("(xy 28 23) (xy 22 23)", ""))

    def test_zone_layers_holes_and_footprint_rotation(self):
        poly = "(polygon (pts (xy 0 0) (xy 6 0) (xy 6 6) (xy 0 6)))"
        hole = "(polygon (pts (xy 1 1) (xy 2 1) (xy 2 2) (xy 1 2)))"
        zones = f'''(zone (net 2) (layers "*.Cu") {poly} {hole})
          (zone (layer "B.Cu") (keepout (vias not_allowed)) {poly})
          (zone (layer "F.Cu") (keepout (pads not_allowed)) {poly})'''
        text = KICAD7_SAMPLE.rstrip()[:-1] + zones + ")"
        text = text.replace("(at 10 10 90)", f'''(at 10 10 90)
            (zone (layer "F.Cu") (keepout (tracks not_allowed)) {poly})''')
        dsn = pe.export_kicad_pcb_to_dsn(text)
        self.assertEqual(dsn.count("(plane GND "), 2)
        self.assertEqual(dsn.count("(window (polygon "), 2)
        self.assertIn('(via_keepout "" (polygon B.Cu ', dsn)
        self.assertIn('(wire_keepout "" (polygon F.Cu 0  10000 -10000  10000 -4000', dsn)
        self.assertNotIn('(keepout ""', dsn)

    def test_dsn_export_and_ses_import_roundtrip(self):
        dsn = pe.export_kicad_pcb_to_dsn(KICAD7_SAMPLE, board_name="sample")
        self.assertIn("(resolution um 10)", dsn)
        self.assertIn("(layer F.Cu", dsn)
        self.assertIn("(polygon F.Cu", dsn)  # 45-degree rotated pad
        self.assertIn("(wiring", dsn)
        self.assertIn('(net SIG_A)', dsn)

        # Synthetic session that replaces SIG_A wire and adds a via on GND
        ses = """(session "sample.ses"
  (base_design "sample.dsn")
  (placement (resolution um 10))
  (was_is)
  (routes
    (resolution um 10)
    (parser (host_cad "HyperRoute"))
    (library_out
      (padstack "Via[0-1]_600:300_um"
        (shape (circle F.Cu 6000))
        (shape (circle B.Cu 6000))
      )
    )
    (network_out
      (net SIG_A
        (wire (path F.Cu 2500  100000 -110000  190000 -100000))
      )
      (net GND
        (wire (path F.Cu 2500  100000 -90000  210000 -100000))
        (via "Via[0-1]_600:300_um" 150000 -100000)
      )
    )
  )
)
"""
        updated = pe.apply_ses_to_kicad_pcb(KICAD7_SAMPLE, dsn, ses, board_name="sample")
        b = pe.parse_kicad_pcb(updated)
        self.assertEqual(len(b.segments), 2)
        groups = pe.compute_copper_pad_groups(updated)
        self.assertEqual(groups["SIG_A"], [["R_FREE-1", "R_LOCK-1"]])
        self.assertEqual(groups["GND"], [["R_FREE-2", "R_LOCK-2"]])

        # Also test reroute_nets mode
        updated2 = pe.apply_ses_to_kicad_pcb(KICAD7_SAMPLE, dsn, ses, board_name="sample", reroute_nets=["SIG_A"])
        self.assertEqual(len(pe.parse_kicad_pcb(updated2).segments), 2)

    def test_read_project_rules_from_kicad_pro(self):
        with tempfile.TemporaryDirectory() as td:
            pcb_p = os.path.join(td, "demo.kicad_pcb")
            pro_p = os.path.join(td, "demo.kicad_pro")
            pro = pe._make_kicad_pro("demo", {**pe.DEFAULT_RULES, "clearance_mm": 0.33, "track_width_mm": 0.44})
            with open(pro_p, "w", encoding="utf-8") as f:
                json.dump(pro, f)
            rules = pe.read_project_rules(pcb_p, overrides={"via_drill_mm": 0.35})
            self.assertAlmostEqual(rules["clearance_mm"], 0.33)
            self.assertAlmostEqual(rules["track_width_mm"], 0.44)
            self.assertAlmostEqual(rules["via_drill_mm"], 0.35)

    def test_preserved_pad_groups_check_detects_breakage(self):
        base_groups = {"NET1": [["A-1", "B-1", "C-1"]], "NET2": [["X-1", "Y-1"]]}
        good_groups = {"NET1": [["A-1", "B-1", "C-1"]], "NET2": [["X-1", "Y-1"]]}
        bad_groups = {"NET1": [["A-1", "B-1"], ["C-1"]], "NET2": [["X-1", "Y-1"]]}
        ok, broken = pe.check_preserved_pad_groups(base_groups, good_groups)
        self.assertTrue(ok)
        self.assertEqual(broken, [])
        ok2, broken2 = pe.check_preserved_pad_groups(base_groups, bad_groups)
        self.assertFalse(ok2)
        self.assertEqual(len(broken2), 1)
        ok3, broken3 = pe.check_preserved_pad_groups(base_groups, bad_groups, ignore_pads=["C-1"])
        self.assertTrue(ok3)
        self.assertEqual(broken3, [])

    def test_circle_and_poly_outline_parsing(self):
        pcb = """(kicad_pcb (version 20260206)
  (layers (0 "F.Cu" signal))
  (gr_circle (center 20 20) (end 30 20) (layer "Edge.Cuts"))
  (footprint "TP" (layer "F.Cu") (at 20 20) (property "Reference" "TP1")
    (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net "N1"))
  )
)
"""
        b = pe.parse_kicad_pcb(pcb)
        self.assertEqual(len(b.outline_pts), 16)
        self.assertAlmostEqual(b.outline_bbox[0], 10.0, places=3)
        self.assertAlmostEqual(b.outline_bbox[2], 30.0, places=3)


class ProxyRankInversionAndScoringTests(unittest.TestCase):
    def test_rank_inversion_detector_hpwl_and_congestion(self):
        cand_a = {
            "candidate_id": "compact_bad",
            "label": "Compact",
            "is_control": True,
            "execution_status": "ok",
            "accepted": True,
            "proxy_hpwl_mm": 80.0,
            "proxy_congestion": 1.2,
            "moved_part_count": 0,
            "connections_routed": 8,
            "connections_total": 10,
            "unrouted": 2,
            "clean_nets": 4,
            "routable_nets": 6,
            "clean_pad_groups": 8,
            "total_pad_groups": 10,
            "vias": 9,
            "total_wirelength_mm": 120.0,
            "expansions": 5000,
            "kicad_drc_new": 0,
        }
        cand_b = {
            **cand_a,
            "candidate_id": "spaced_good",
            "label": "Spaced",
            "is_control": False,
            "proxy_hpwl_mm": 110.0,
            "proxy_congestion": 1.6,
            "moved_part_count": 2,
            "connections_routed": 10,
            "unrouted": 0,
            "clean_nets": 6,
            "clean_pad_groups": 10,
            "vias": 2,
            "total_wirelength_mm": 105.0,
            "expansions": 1800,
        }
        cand_c = {
            **cand_b,
            "candidate_id": "drc_broken",
            "proxy_hpwl_mm": 60.0,
            "proxy_congestion": 0.8,
            "kicad_drc_new": 2,
            "accepted": False,
        }
        comp = pe.compare_placement_alternatives([cand_a, cand_b, cand_c], control_id="compact_bad")
        self.assertEqual(comp["best_accepted_id"], "spaced_good")
        self.assertEqual(comp["candidates"][0]["candidate_id"], "spaced_good")
        self.assertEqual(comp["candidates"][-1]["candidate_id"], "drc_broken")
        self.assertEqual(comp["candidates"][0]["delta_vs_control"]["gain_source"], "placement_change")
        self.assertEqual(comp["candidates"][1]["delta_vs_control"]["gain_source"], "fixed_placement_control")

        inv = comp["proxy_rank_inversions"]
        self.assertTrue(inv["has_inversion"])
        self.assertGreaterEqual(inv["by_metric"]["proxy_hpwl_mm"]["inversion_count"], 2)
        self.assertGreaterEqual(inv["by_metric"]["proxy_congestion"]["inversion_count"], 2)

        md = pe.format_comparison_markdown(comp)
        self.assertIn("spaced_good", md)
        self.assertIn("Proxy-vs-Actual Rank Inversions Detected", md)
        self.assertIn("control (fixed)", md)

    def test_path_free_serialization_and_sanitization(self):
        dirty = {
            "note": r"failed at C:\Users\lee\secret\board.kicad_pcb and /home/dev/private/out.json",
            "nested": ["/tmp/work/file.dsn", ("C:/proj/sub/a.ses",)],
        }
        js = pe.serialize_report_json(dirty)
        self.assertNotIn("C:\\Users", js)
        self.assertNotIn("C:/proj", js)
        self.assertNotIn("/home/dev", js)
        self.assertNotIn("/tmp/work", js)
        parsed = json.loads(js)
        self.assertEqual(parsed["schema_version"], 1)
        self.assertIn("board.kicad_pcb", parsed["note"])
        self.assertIn("out.json", parsed["note"])

    def test_offline_led_matrix_block_vs_flat_and_proxy_inversion_protocols(self):
        # 1. LED matrix unlocked + locked with deterministic mock route_runner
        def fake_led_runner(cid, pcb_text):
            if cid.endswith("_rot_180"):
                # Connect D2 pads cleanly
                return {
                    "execution_status": "ok",
                    "connections_routed": 20,
                    "connections_total": 20,
                    "unrouted": 0,
                    "clean_nets": 10,
                    "routable_nets": 10,
                    "clean_pad_groups": 20,
                    "total_pad_groups": 20,
                    "vias": 0,
                    "total_wirelength_mm": 64.0,
                    "expansions": 900,
                    "kicad_drc_new": 0,
                    "previously_connected_preserved": True,
                }
            return {
                "execution_status": "ok",
                "connections_routed": 18,
                "connections_total": 20,
                "unrouted": 2,
                "clean_nets": 8,
                "routable_nets": 10,
                "clean_pad_groups": 18,
                "total_pad_groups": 20,
                "vias": 0,
                "total_wirelength_mm": 61.0,
                "expansions": 4500,
                "kicad_drc_new": 0,
                "previously_connected_preserved": True,
            }

        res_u = pe.run_led_matrix_rotation_eval(target_locked=False, route_runner=fake_led_runner)
        self.assertTrue(res_u["offered"])
        self.assertFalse(res_u["locked_refused"])
        self.assertEqual(res_u["offer"]["ref"], "D2")
        self.assertEqual(res_u["offer"]["angle_deg"], 180)
        self.assertEqual(res_u["offer"]["kicad_drc_new"], 0)
        self.assertEqual(len(res_u["offer"]["affected_pads"]), 4)

        res_l = pe.run_led_matrix_rotation_eval(target_locked=True, route_runner=fake_led_runner)
        self.assertFalse(res_l["offered"])
        self.assertTrue(res_l["locked_refused"])
        self.assertTrue(res_l["footprint_stayed_put"])
        self.assertEqual(len(res_l["refusals"]), 3)
        self.assertTrue(all(r["reason"] == "footprint_locked" for r in res_l["refusals"]))

        # 2. Block-guided vs flat A/B offline
        def fake_bf_runner(cid, pcb_text):
            if cid == "block_guided_placement":
                return {
                    "execution_status": "ok",
                    "connections_routed": 16,
                    "connections_total": 16,
                    "unrouted": 0,
                    "clean_nets": 12,
                    "routable_nets": 12,
                    "clean_pad_groups": 16,
                    "total_pad_groups": 16,
                    "vias": 2,
                    "total_wirelength_mm": 140.0,
                    "expansions": 2100,
                    "kicad_drc_new": 0,
                }
            return {
                "execution_status": "ok",
                "connections_routed": 16,
                "connections_total": 16,
                "unrouted": 0,
                "clean_nets": 12,
                "routable_nets": 12,
                "clean_pad_groups": 16,
                "total_pad_groups": 16,
                "vias": 8,
                "total_wirelength_mm": 260.0,
                "expansions": 6200,
                "kicad_drc_new": 0,
            }

        res_bf = pe.run_block_vs_flat_eval(route_runner=fake_bf_runner)
        self.assertGreater(res_bf["domain_separation_delta"], 0.3)
        self.assertEqual(res_bf["comparison"]["best_accepted_id"], "block_guided_placement")
        self.assertEqual(res_bf["block_guided"]["domain_separation"]["crossing_footprint_count"], 0)

        # 3. Proxy inversion offline
        def fake_pi_runner(cid, pcb_text):
            if cid == "compact_crossed":
                return {
                    "execution_status": "ok", "connections_routed": 2, "connections_total": 4,
                    "unrouted": 2, "clean_nets": 2, "routable_nets": 4, "clean_pad_groups": 2,
                    "total_pad_groups": 4, "vias": 0, "total_wirelength_mm": 30.0,
                    "expansions": 3000, "kicad_drc_new": 0,
                }
            return {
                "execution_status": "ok", "connections_routed": 4, "connections_total": 4,
                "unrouted": 0, "clean_nets": 4, "routable_nets": 4, "clean_pad_groups": 4,
                "total_pad_groups": 4, "vias": 0, "total_wirelength_mm": 88.0,
                "expansions": 600, "kicad_drc_new": 0,
            }

        res_pi = pe.run_proxy_inversion_eval(route_runner=fake_pi_runner)
        self.assertTrue(res_pi["comparison"]["proxy_rank_inversions"]["has_inversion"])
        self.assertEqual(res_pi["comparison"]["best_accepted_id"], "spaced_uncrossed")

    def test_clean_scores_with_drc_attribution(self):
        routed_drc = {
            "violations": [
                {"type": "clearance", "items": [{"description": "Track [SIG_A] on F.Cu"}]},
            ],
            "unconnected_nets": {},
        }
        clean = pe._compute_clean_scores(KICAD7_SAMPLE, KICAD7_SAMPLE, routed_drc, {"violations": []})
        self.assertEqual(clean["new_drc_count"], 1)
        self.assertEqual(clean["clean_nets"], 0)

        unattr_drc = {"violations": [{"type": "board_error", "items": []}], "unconnected_nets": {}}
        clean2 = pe._compute_clean_scores(KICAD7_SAMPLE, KICAD7_SAMPLE, unattr_drc, {"violations": []})
        self.assertEqual(clean2["clean_pad_groups"], 0)

    def test_mocked_external_runners_and_cli(self):
        # Missing executables raise PlacementEvalError cleanly
        with self.assertRaises(pe.PlacementEvalError):
            pe.run_kicad_drc("board.kicad_pcb", kicad_cli="definitely_missing_kicad_cli_xyz")
        with self.assertRaises(pe.PlacementEvalError):
            pe.route_and_verify_pcb(KICAD7_SAMPLE, router="/nonexistent/hyperroute")

        # Mocked run_kicad_drc success and failure
        with tempfile.TemporaryDirectory() as td:
            fake_cli = os.path.join(td, "kicad-cli")
            with open(fake_cli, "w", encoding="utf-8") as f:
                f.write("")
            drc_out = os.path.join(td, "drc.json")

            def fake_run_hidden(cmd, **kwargs):
                out_idx = cmd.index("--output") + 1
                with open(cmd[out_idx], "w", encoding="utf-8") as f:
                    json.dump({"violations": [], "unconnected_items": []}, f)
                return mock.Mock(returncode=0, stdout="", stderr="")

            with mock.patch.object(pe.rt, "run_hidden", side_effect=fake_run_hidden):
                res = pe.run_kicad_drc("board.kicad_pcb", drc_json_path=drc_out, kicad_cli=fake_cli)
                self.assertEqual(res["violation_count"], 0)

            with mock.patch.object(pe.rt, "run_hidden", return_value=mock.Mock(returncode=1, stderr="boom")):
                with self.assertRaises(pe.PlacementEvalError):
                    pe.run_kicad_drc("board.kicad_pcb", drc_json_path=drc_out, kicad_cli=fake_cli)

            # CLI transform & prepare-reference-free
            pcb_in = os.path.join(td, "in.kicad_pcb")
            pcb_out = os.path.join(td, "out.kicad_pcb")
            js_out = os.path.join(td, "out.json")
            with open(pcb_in, "w", encoding="utf-8") as f:
                f.write(KICAD7_SAMPLE)

            buf = io.StringIO()
            with redirect_stdout(buf):
                rc_locked = pe.main(["transform", "--pcb", pcb_in, "--ref", "R_LOCK", "--angle-deg", "180"])
            self.assertEqual(rc_locked, 2)
            self.assertEqual(json.loads(buf.getvalue())["reason"], "footprint_locked")

            rc_ok = pe.main([
                "transform", "--pcb", pcb_in, "--ref", "R_FREE", "--angle-deg", "90",
                "--out-pcb", pcb_out, "--json-out", js_out,
            ])
            self.assertEqual(rc_ok, 0)
            self.assertTrue(os.path.isfile(pcb_out))

            rc_rf = pe.main([
                "prepare-reference-free", "--pcb", pcb_in, "--out-pcb", pcb_out,
                "--fixed-refs", "R_LOCK", "--json-out", js_out,
            ])
            self.assertEqual(rc_rf, 0)
            with open(js_out, encoding="utf-8") as f:
                self.assertEqual(json.loads(f.read())["movable_refs"], ["R_FREE"])

            # CLI error path when router missing
            err_buf = io.StringIO()
            with redirect_stderr(err_buf):
                rc_err = pe.main(["led-matrix", "--router", "/missing/router"])
            self.assertEqual(rc_err, 1)
            self.assertIn("error:", err_buf.getvalue())

            # Mocked CLI subcommands led-matrix, block-vs-flat, proxy-inversion with --md-out and --json-out
            md_out = os.path.join(td, "report.md")
            stub_res = {"schema_version": 1, "markdown": "### Stub\n"}
            with mock.patch.object(pe, "run_led_matrix_rotation_eval", return_value=stub_res):
                self.assertEqual(pe.main(["led-matrix", "--json-out", js_out, "--md-out", md_out]), 0)
            with mock.patch.object(pe, "run_block_vs_flat_eval", return_value=stub_res):
                self.assertEqual(pe.main(["block-vs-flat", "--json-out", js_out, "--md-out", md_out]), 0)
            with mock.patch.object(pe, "run_proxy_inversion_eval", return_value=stub_res):
                self.assertEqual(pe.main(["proxy-inversion", "--json-out", js_out, "--md-out", md_out]), 0)
            self.assertTrue(os.path.isfile(md_out))

    def test_route_and_verify_pcb_mocked_and_ses_removal(self):
        with tempfile.TemporaryDirectory() as td:
            fake_router = os.path.join(td, "hyperroute.exe")
            fake_cli = os.path.join(td, "kicad-cli.exe")
            for p in (fake_router, fake_cli):
                with open(p, "w", encoding="utf-8") as f:
                    f.write("")

            ses_text = """(session "mock.ses"
  (base_design "mock.dsn")
  (placement (resolution um 10))
  (was_is)
  (routes
    (resolution um 10)
    (library_out
      (padstack "Via[0-1]_600:300_um"
        (shape (circle F.Cu 6000))
        (shape (circle B.Cu 6000))
      )
    )
    (network_out
      (net SIG_A
        (wire (path F.Cu 2500  100000 -110000  190000 -100000))
      )
      (net GND
        (wire (path F.Cu 2500  100000 -90000  150000 -100000))
        (via "Via[0-1]_600:300_um" 150000 -100000)
        (wire (path B.Cu 2500  150000 -100000  210000 -100000))
      )
    )
  )
)
"""

            def fake_run_hidden(cmd, **kwargs):
                if cmd[0] == fake_cli:
                    out_idx = cmd.index("--output") + 1
                    with open(cmd[out_idx], "w", encoding="utf-8") as f:
                        json.dump({"violations": [], "unconnected_items": []}, f)
                    return mock.Mock(returncode=0, stdout="", stderr="")
                ses_idx = cmd.index("--output") + 1
                rep_idx = cmd.index("--report") + 1
                with open(cmd[ses_idx], "w", encoding="utf-8") as f:
                    f.write(ses_text)
                with open(cmd[rep_idx], "w", encoding="utf-8") as f:
                    json.dump({"connections": 2, "connections_routed": 2, "work": {"expansions": 321}}, f)
                return mock.Mock(returncode=0, stdout="", stderr="")

            with mock.patch.object(pe.rt, "run_hidden", side_effect=fake_run_hidden):
                rr = pe.route_and_verify_pcb(
                    KICAD7_SAMPLE,
                    router=fake_router,
                    board_name="mock",
                    pro_dict=pe._make_kicad_pro("mock", pe.DEFAULT_RULES),
                    only_nets=["SIG_A", "GND"],
                    reroute_nets=["GND"],
                    kicad_cli=fake_cli,
                )
            self.assertEqual(rr["execution_status"], "ok")
            self.assertEqual(rr["expansions"], 321)
            self.assertEqual(rr["kicad_drc_new"], 0)
            self.assertEqual(rr["vias"], 1)

            # KiCad cuts its list short on the routed board: the number of opens is not known.
            def cut_list(cmd, **kwargs):
                result = fake_run_hidden(cmd, **kwargs)
                if cmd[0] == fake_cli:
                    with open(cmd[cmd.index("--output") + 1], "w", encoding="utf-8") as f:
                        json.dump({"violations": [], "unconnected_items": [{}] * pe.ns.DRC_UNCONNECTED_CAP}, f)
                return result

            with mock.patch.object(pe.rt, "run_hidden", side_effect=cut_list):
                with self.assertRaisesRegex(pe.PlacementEvalError, "cut its list of open connections at 499"):
                    pe.route_and_verify_pcb(KICAD7_SAMPLE, router=fake_router, kicad_cli=fake_cli)

            # Test router non-zero failure path
            def fail_router(cmd, **kwargs):
                if cmd[0] == fake_cli:
                    out_idx = cmd.index("--output") + 1
                    with open(cmd[out_idx], "w", encoding="utf-8") as f:
                        json.dump({"violations": [], "unconnected_items": []}, f)
                    return mock.Mock(returncode=0, stdout="", stderr="")
                return mock.Mock(returncode=1, stdout="", stderr="router crash")

            with mock.patch.object(pe.rt, "run_hidden", side_effect=fail_router):
                with self.assertRaises(pe.PlacementEvalError):
                    pe.route_and_verify_pcb(KICAD7_SAMPLE, router=fake_router, kicad_cli=fake_cli)

        # Test SES removal of existing wire and via + multi-element copper connectivity (pad-pad, pad-via, via-via)
        dsn = pe.export_kicad_pcb_to_dsn(KICAD7_SAMPLE, board_name="rem")
        empty_ses = """(session "rem.ses"
  (base_design "rem.dsn")
  (placement (resolution um 10))
  (was_is)
  (routes
    (resolution um 10)
    (library_out)
    (network_out
      (net SIG_A)
      (net GND)
    )
  )
)
"""
        stripped = pe.apply_ses_to_kicad_pcb(KICAD7_SAMPLE, dsn, empty_ses, board_name="rem")
        sb = pe.parse_kicad_pcb(stripped)
        self.assertEqual(len(sb.segments), 0)
        self.assertEqual(len(sb.vias), 0)

        # Multi-hop copper connectivity: pad-pad touch, pad-via, seg-via, via-via, 1-block domain separation
        chain_pcb = """(kicad_pcb (version 20260206)
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (gr_poly (pts (xy 0 0) (xy 30 0) (xy 30 20) (xy 0 20)) (layer "Edge.Cuts"))
  (footprint "FP" (layer "F.Cu") (at 5 5) (property "Reference" "A1")
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "N"))
    (pad "2" smd rect (at 0.4 0) (size 1 1) (layers "F.Cu") (net "N"))
  )
  (footprint "FP" (layer "F.Cu") (at 20 5) (property "Reference" "A2")
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "B.Cu") (net "N"))
  )
  (via (at 5.4 5) (size 0.8) (drill 0.3) (layers "F.Cu" "B.Cu") (net "N"))
  (via (at 5.8 5) (size 0.8) (drill 0.3) (layers "F.Cu" "B.Cu") (net "N"))
  (segment (start 5.8 5) (end 12 5) (width 0.3) (layer "B.Cu") (net "N"))
  (segment (start 12 5) (end 20 5) (width 0.3) (layer "B.Cu") (net "N"))
)
"""
        groups = pe.compute_copper_pad_groups(chain_pcb)
        self.assertEqual(groups["N"], [["A1-1", "A1-2", "A2-1"]])
        single_sep = pe.compute_domain_separation(pe.parse_kicad_pcb(chain_pcb), {"A1": "only_block"})
        self.assertEqual(single_sep["separation_score"], 1.0)
        self.assertEqual(pe._extract_expansions({"expansions": 42}), 42)
        self.assertEqual(pe._extract_expansions("bad"), 0)
        with self.assertRaises(pe.PlacementEvalError):
            pe.compare_placement_alternatives([])


def _trial_board(count=2):
    # Each pair of parts shares two short nets. All parts can move.
    parts = []
    for i in range(count):
        parts.append({"ref": f"R{i}", "x_mm": 3 + 5 * (i % 20), "y_mm": 4 + 5 * (i // 20),
                      "pads": [(str(j), "smd", "rect", 0, y, 0.8, 0.8, None, f"N{i // 2}_{j}")
                               for j, y in enumerate((-1, 1), 1)]})
    return pe._make_kicad10_pcb("trial", 5 * min(count, 20) + 2, 5 * ((count + 19) // 20) + 3,
                                parts, origin=(0, 0))


class PlacementTrialTests(unittest.TestCase):
    def test_moves_start_at_input_and_keep_the_fixed_parts(self):
        text = _trial_board()
        frozen, rejected = pe._trial_placements(text, {
            "a": [{"ref": "R0", "x_mm": 4}], "b": [{"ref": "R1", "x_mm": 7}],
            "wall": [{"ref": "R1", "x_mm": 12}], "overlap": [{"ref": "R0", "x_mm": 8}]})
        self.assertEqual(set(rejected), {"wall", "overlap"})
        self.assertEqual(frozen["input"], text)
        self.assertEqual(pe.parse_kicad_pcb(frozen["b"]).footprints_by_ref["R0"].x_mm, 3)
        for ref in ("R_LOCK", "R_FREE", "unknown"):
            with self.assertRaises(pe.PlacementEvalError):
                pe._trial_placements(KICAD7_SAMPLE, {"a": [{"ref": ref}]})
        with self.assertRaises(pe.PlacementEvalError):
            pe._trial_placements(text, {"input": []})

    def test_trial_command_and_invalid_limits(self):
        text = _trial_board()
        with tempfile.TemporaryDirectory() as tmp:
            pcb = os.path.join(tmp, "trial.kicad_pcb")
            spec = os.path.join(tmp, "spec.json")
            for path, data in ((pcb, text), (spec, '{"alternatives": {}}'),
                               (os.path.join(tmp, "trial.kicad_pro"), "{}")):
                with open(path, "w", encoding="utf-8") as f:
                    f.write(data)
            args = ["trials", "--pcb", pcb, "--candidates", spec, "--router", "router"]
            with mock.patch.object(pe, "evaluate_placement_trials", return_value={"ok": True}) as evaluate, \
                    redirect_stdout(io.StringIO()) as stream:
                self.assertEqual(pe.main(args), 0)
                self.assertTrue(json.loads(stream.getvalue())["ok"])
                self.assertEqual(evaluate.call_args.kwargs["alternatives"], {})
            with open(os.path.join(tmp, "trial.kicad_dru"), "w", encoding="utf-8") as f:
                f.write("(version 1)")
            with redirect_stderr(io.StringIO()):
                self.assertEqual(pe.main(args), 1)
        for settings in ({"budget": 0}, {"coarse_um": 100}, {"pin_rules": [{"soft_mm": -1}]}):
            with self.assertRaises(pe.PlacementEvalError):
                pe.evaluate_placement_trials(text, {}, router="router", **settings)
        for data in ({}, {"passes": 3, "failed_connections": 0, "contested_cells": 0, "expansions": 1}):
            with mock.patch.object(pe.rt, "run_hidden", return_value=mock.Mock(returncode=0, stdout=json.dumps(data))):
                with self.assertRaises(pe.PlacementEvalError):
                    pe._trial_counts("a.dsn", "router", pe.DEFAULT_RULES, 100, 2, 100)

    def test_charge_every_trial_and_keep_the_input_on_equal_quality(self):
        rows = {cid: {"verified": True, "expansions": 100, "vias": 1, "excess_soft_mm": 0,
                      "normal": {"expansions": 2, "budget_reached": False,
                                 "failed_connections": 0, "contested_cells": 0}}
                for cid in ("z", "input", "b", "a")}
        def ranks():
            return pe._trial_ranks(rows, "normal")

        self.assertEqual(ranks()["top_two"], ["a", "b"])
        self.assertEqual(ranks()["selected"], "input")
        self.assertEqual(ranks()["total_expansions"], 308)
        rows["b"]["vias"] = 0
        self.assertEqual(ranks()["selected"], "b")
        rows["b"]["verified"] = False
        self.assertEqual(ranks()["selected"], "input")
        rows["b"]["verified"] = True
        rows["b"]["normal"]["failed_connections"] = 1
        self.assertTrue(ranks()["missed_winner"])
        self.assertFalse(ranks()["accepted"])
        rows["b"]["normal"]["failed_connections"] = 0
        rows["z"]["normal"]["expansions"] = 94
        self.assertFalse(ranks()["accepted"])
        rows["z"]["normal"].update(expansions=2, budget_reached=True)
        self.assertFalse(ranks()["accepted"])

    def test_check_groups_rules_and_pin_limits_after_the_full_route(self):
        text = _trial_board()
        moves = {str(x): [{"ref": "R1", "x_mm": x}] for x in (6, 7, 9, 10)}
        pins = [{"net": "N0_1", "ref": "R1", "part_pin": "1", "target": "R0", "pin": "1",
                 "soft_mm": 4, "hard_mm": 6}]
        def full(board, **kwargs):
            x = pe.parse_kicad_pcb(board).footprints_by_ref["R1"].x_mm
            segment = f'(segment (start 3 3) (end {x} 3) (width 0.2) (layer "F.Cu") (net "N0_1"))'
            routed = board if x == 6 else board.rstrip()[:-1] + segment + ")"
            return {"routed_pcb_text": routed, "unrouted": 1, "expansions": 100,
                    "total_wirelength_mm": x - 3, "vias": 0, "kicad_drc_total": int(x == 7),
                    "kicad_drc_new": 0, "kicad_drc_baseline": 0, "kicad_unconnected": 1,
                    "route_report": {"grid_um": 100, "verifier_violations": [], "existing_violations": [],
                                     "stopped_early": False, "connections_off_board": 0}}

        counts = {"passes": 1, "failed_connections": 0, "contested_cells": 0,
                  "expansions": 2, "budget_reached": False}
        with mock.patch.object(pe, "run_kicad_drc", return_value={"violation_count": 0}), \
                mock.patch.object(pe, "route_and_verify_pcb", side_effect=full) as route, \
                mock.patch.object(pe.rt, "run_hidden", return_value=mock.Mock(returncode=0, stdout=json.dumps(counts))):
            report = pe.evaluate_placement_trials(text, moves, router="router", pin_rules=pins, workers=4)
        self.assertEqual(route.call_count, 4)
        self.assertIn("10", report["rejected"])
        self.assertEqual(report["evaluation_expansions"], 416)
        rows = report["candidates"]
        self.assertEqual(rows["9"]["excess_soft_mm"], 2)
        self.assertEqual(len(rows["6"]["lost_groups"]), 1)
        self.assertFalse(rows["6"]["verified"])
        self.assertFalse(rows["7"]["verified"])
        self.assertTrue(rows["input"]["verified"])
        for result in report["comparisons"].values():
            self.assertEqual(result["selected"], "input")


class LiveKiCadPlacementEvalTests(unittest.TestCase):
    def setUp(self):
        self.router, self.kicad_cli, self.require = _live_env()
        if not self.router or not os.path.isfile(self.router) or not self.kicad_cli:
            msg = f"live test needs KR_ROUTER (got {self.router!r}) and kicad-cli (got {self.kicad_cli!r})"
            if self.require:
                self.fail(msg)
            self.skipTest(msg)

    def test_trial_ranks_are_the_same_with_one_and_four_workers(self):
        for count in (2, 200):
            text = _trial_board(count)
            moves = {"b": [{"ref": "R1", "x_mm": 7}], "a": [{"ref": "R1", "x_mm": 7}]}
            kwargs = dict(router=self.router, kicad_cli=self.kicad_cli,
                          pro_dict=pe._make_kicad_pro("trial", pe.DEFAULT_RULES))
            serial = pe.evaluate_placement_trials(text, moves, workers=1, **kwargs)
            parallel = pe.evaluate_placement_trials(text, dict(reversed(list(moves.items()))), workers=4, **kwargs)
            self.assertEqual(serial, parallel)
            for pitch in ("coarse", "normal"):
                result = serial["comparisons"][pitch]
                self.assertEqual(result["top_two"], ["a", "b"])
                self.assertEqual(result["selected"], "input")
            for row in serial["candidates"].values():
                self.assertEqual(row["lost_groups"], [])
                self.assertEqual(row["kicad_drc_total"], 0)
                self.assertEqual(row["kicad_unconnected"], 0)
                self.assertTrue(row["verified"])

    def test_trial_rechecks_refilled_copper(self):
        report = pe.evaluate_placement_trials(_pour_and_keepout(), {}, router=self.router,
                                               kicad_cli=self.kicad_cli,
                                               pro_dict=pe._make_kicad_pro("zones", pe.DEFAULT_RULES))
        self.assertTrue(report["candidates"]["input"]["pours_ok"])
        self.assertEqual(report["comparisons"]["normal"]["selected"], "input")

    def test_live_pour_and_keepout_round_trip(self):
        text = _pour_and_keepout()
        result = pe.route_and_verify_pcb(text, router=self.router, kicad_cli=self.kicad_cli,
                                         pro_dict=pe._make_kicad_pro("zones", pe.DEFAULT_RULES))
        self.assertEqual(result["connections_routed"], 1)
        self.assertEqual(result["kicad_unconnected"], 0)
        self.assertEqual(result["kicad_drc_new"], 0)
        self.assertEqual(result["routed_pcb_text"].count("(zone "), 2)
        self.assertGreater(result["total_wirelength_mm"], 22)

    def test_live_led_matrix_unlocked_and_locked(self):
        unlocked = pe.run_led_matrix_rotation_eval(
            router=self.router,
            kicad_cli=self.kicad_cli,
            target_locked=False,
        )
        # Control at 0° must have at least one open connection; 180° closes it cleanly with 0 new DRC!
        self.assertGreater(unlocked["control"]["unrouted"], 0, unlocked["markdown"])
        self.assertTrue(unlocked["offered"], unlocked["markdown"])
        self.assertFalse(unlocked["locked_refused"])
        self.assertEqual(unlocked["offer"]["ref"], "D2")
        self.assertEqual(unlocked["offer"]["angle_deg"], 180)
        self.assertEqual(unlocked["offer"]["offered_unrouted"], 0)
        self.assertEqual(unlocked["offer"]["kicad_drc_new"], 0)
        self.assertTrue(unlocked["offer"]["previously_connected_preserved"])

        # Same board with D2 locked must refuse all rotations and stay put
        locked = pe.run_led_matrix_rotation_eval(
            router=self.router,
            kicad_cli=self.kicad_cli,
            target_locked=True,
        )
        self.assertFalse(locked["offered"])
        self.assertTrue(locked["locked_refused"])
        self.assertTrue(locked["footprint_stayed_put"])
        self.assertEqual(len(locked["refusals"]), 3)
        self.assertTrue(all(r["reason"] == "footprint_locked" for r in locked["refusals"]))

        # Verify path-free JSON serialization
        js = pe.serialize_report_json(unlocked)
        self.assertNotIn("C:\\", js)
        self.assertNotIn("D:\\", js)

    def test_live_proxy_rank_inversion(self):
        res = pe.run_proxy_inversion_eval(router=self.router, kicad_cli=self.kicad_cli)
        comp = res["comparison"]
        by_id = {c["candidate_id"]: c for c in comp["candidates"]}
        self.assertLess(by_id["compact_crossed"]["proxy_hpwl_mm"], by_id["spaced_uncrossed"]["proxy_hpwl_mm"])
        self.assertEqual(by_id["spaced_uncrossed"]["unrouted"], 0, res["markdown"])
        self.assertEqual(by_id["spaced_uncrossed"]["vias"], 0, res["markdown"])
        self.assertEqual(by_id["spaced_uncrossed"]["kicad_drc_new"], 0, res["markdown"])
        self.assertGreater(
            pe.actual_routing_rank_key(by_id["spaced_uncrossed"]),
            pe.actual_routing_rank_key(by_id["compact_crossed"]),
            res["markdown"],
        )
        self.assertEqual(comp["best_accepted_id"], "spaced_uncrossed")
        self.assertTrue(comp["proxy_rank_inversions"]["has_inversion"], res["markdown"])
        self.assertGreaterEqual(comp["proxy_rank_inversions"]["by_metric"]["proxy_hpwl_mm"]["inversion_count"], 1)

    def test_live_reference_free_block_vs_flat(self):
        res = pe.run_block_vs_flat_eval(router=self.router, kicad_cli=self.kicad_cli)
        self.assertTrue(res["reference_free_staging"]["reference_free"])
        self.assertEqual(res["flat"]["kicad_drc_new"], 0, res["markdown"])
        self.assertEqual(res["block_guided"]["kicad_drc_new"], 0, res["markdown"])
        self.assertEqual(res["block_guided"]["unrouted"], 0, res["markdown"])
        self.assertGreater(res["domain_separation_delta"], 0.3)
        self.assertLess(res["block_guided"]["total_wirelength_mm"], res["flat"]["total_wirelength_mm"])
        self.assertEqual(res["comparison"]["best_accepted_id"], "block_guided_placement")


if __name__ == "__main__":
    unittest.main()
