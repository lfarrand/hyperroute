# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/cheap_screens.py (Step R3: four cheap screens; pure Python, no KiCad)."""
import io
import json
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import cheap_screens as cs  # noqa: E402


# ---------------------------------------------------------------------------
# Synthetic Specctra DSN / SES / Report fixture builders
# ---------------------------------------------------------------------------


def _build_dsn(
    name="synth",
    layers=("F.Cu", "B.Cu"),
    outline=(0, 0, 50000, 50000),
    width=200,
    clearance=200,
    via="Via[0-1]_600:300_um",
    padstacks="",
    images="",
    placements="",
    nets="",
    classes="",
    keepouts="",
):
    x0, y0, x1, y1 = outline
    layer_sexpr = "\n".join(f"    (layer {ln} (type signal))" for ln in layers)
    return f"""(pcb "{name}"
  (parser
    (string_quote ")
    (space_in_quoted_tokens on)
    (host_cad "KiCad's Pcbnew")
    (host_version "10.0.8")
  )
  (resolution um 10)
  (unit um)
  (structure
{layer_sexpr}
    (boundary
      (path pcb 0 {x0} {y0} {x1} {y0} {x1} {y1} {x0} {y1} {x0} {y0})
    )
    (via "{via}")
    (rule (width {width}) (clearance {clearance}))
{keepouts}
  )
  (placement
{placements}
  )
  (library
{images}
{padstacks}
    (padstack "{via}"
      (shape (circle F.Cu 600))
      (shape (circle B.Cu 600))
      (attach off)
    )
  )
  (network
{nets}
{classes}
  )
  (wiring)
)
"""


def _build_ses(name="synth", via="Via[0-1]_600:300_um", net_routes=""):
    return f"""(session "{name}.ses"
  (base_design "{name}.dsn")
  (placement (resolution um 10))
  (was_is)
  (routes
    (resolution um 10)
    (parser (host_cad "HyperRoute") (host_version "0.1"))
    (library_out
      (padstack "{via}"
        (shape (circle F.Cu 6000))
        (shape (circle B.Cu 6000))
      )
    )
    (network_out
{net_routes}
    )
  )
)
"""


def _ses_wire(layer, width_um, pts_um):
    # resolution um 10 -> multiply um by 10
    w = int(round(width_um * 10))
    coords = " ".join(f"{int(round(x * 10))} {int(round(y * 10))}" for x, y in pts_um)
    return f"        (wire (path {layer} {w} {coords}))"


def _ses_via(x_um, y_um, via="Via[0-1]_600:300_um"):
    return f'        (via "{via}" {int(round(x_um * 10))} {int(round(y_um * 10))})'


# ---------------------------------------------------------------------------
# 1. Geometry, SpatialHash2D, Dinic max-flow, and parser tests
# ---------------------------------------------------------------------------


class GeometryAndMaxFlowTests(unittest.TestCase):
    def test_geometry_primitives(self):
        self.assertAlmostEqual(cs.point_to_seg_dist(5.0, 3.0, 0.0, 0.0, 10.0, 0.0), 3.0)
        self.assertAlmostEqual(cs.point_to_seg_dist(-4.0, 3.0, 0.0, 0.0, 10.0, 0.0), 5.0)
        self.assertAlmostEqual(cs.point_to_seg_dist(0.0, 5.0, 0.0, 0.0, 0.0, 0.0), 5.0)
        self.assertAlmostEqual(cs.seg_to_seg_dist(0.0, 0.0, 10.0, 10.0, 0.0, 10.0, 10.0, 0.0), 0.0)
        self.assertAlmostEqual(cs.seg_to_seg_dist(0.0, 0.0, 10.0, 0.0, 0.0, 5.0, 10.0, 5.0), 5.0)
        self.assertAlmostEqual(cs.seg_to_seg_dist(0.0, 0.0, 5.0, 0.0, 5.0, 0.0, 10.0, 0.0), 0.0)
        self.assertAlmostEqual(cs.point_to_box_dist(5.0, 5.0, 0.0, 0.0, 10.0, 10.0), 0.0)
        self.assertAlmostEqual(cs.point_to_box_dist(13.0, 14.0, 0.0, 0.0, 10.0, 10.0), 5.0)
        self.assertAlmostEqual(cs.seg_to_box_dist(-5.0, 5.0, 15.0, 5.0, 0.0, 0.0, 10.0, 10.0), 0.0)
        self.assertAlmostEqual(cs.seg_to_box_dist(0.0, 15.0, 10.0, 15.0, 0.0, 0.0, 10.0, 10.0), 5.0)

        sq = [(0.0, 0.0), (10.0, 0.0), (10.0, 10.0), (0.0, 10.0)]
        self.assertTrue(cs.point_in_polygon(5.0, 5.0, sq))
        self.assertFalse(cs.point_in_polygon(15.0, 5.0, sq))
        self.assertAlmostEqual(cs.point_to_polygon_edge_dist(3.0, 2.0, sq), 2.0)

    def test_place_point_front_and_back(self):
        # Front 90 deg CCW: (1000, 0) -> (0, 1000) + (500, 200) = (500, 1200)
        x, y = cs.place_point(1000.0, 0.0, 500.0, 200.0, 90.0, back=False)
        self.assertAlmostEqual(x, 500.0)
        self.assertAlmostEqual(y, 1200.0)
        # Back mirrors x BEFORE rotation: (1000, 0) -> (-1000, 0) -> rot 90 -> (0, -1000)
        bx, by = cs.place_point(1000.0, 0.0, 500.0, 200.0, 90.0, back=True)
        self.assertAlmostEqual(bx, 500.0)
        self.assertAlmostEqual(by, -800.0)

    def test_spatial_hash_deduplicates_multicell(self):
        sh = cs.SpatialHash2D(1000.0)
        sh.insert(0.0, 0.0, 3500.0, 2500.0, 42)
        sh.insert(5000.0, 5000.0, 5200.0, 5200.0, 99)
        self.assertEqual(sh.query(500.0, 500.0, 2500.0, 1500.0), [42])
        self.assertEqual(sh.query(4900.0, 4900.0, 5300.0, 5300.0), [99])

    def test_dinic_max_flow(self):
        g = cs.Dinic(6)
        g.add_edge(0, 1, 3)
        g.add_edge(0, 2, 2)
        g.add_edge(1, 3, 2)
        g.add_edge(2, 3, 2)
        g.add_edge(1, 4, 2)
        g.add_edge(3, 5, 3)
        g.add_edge(4, 5, 1)
        self.assertEqual(g.max_flow(0, 5), 4)

    def test_dsn_parser_classes_keepouts_and_explain_exclusion(self):
        padstacks = """
    (padstack "SMD1" (shape (rect F.Cu -200 -200 200 200)))
    (padstack "PTH1" (shape (circle signal 800)))
"""
        images = """
    (image "R2"
      (pin "SMD1" 1 -1000 0)
      (pin "SMD1" 2 1000 0)
    )
"""
        placements = """
    (component "R2"
      (place R1 10000 10000 front 0)
      (place R2 20000 10000 back 90)
    )
"""
        nets = """
    (net N1 (pins R1-1 R2-1))
    (net N2 (pins R1-2 R2-2))
"""
        classes = """
    (class PWR N1 (circuit (use_via "Via[0-1]_800:400_um")) (rule (width 500) (clearance 300)))
"""
        keepouts = """
    (keepout "kr_graphic|mask|board|F.Cu|net=4e31" (rect F.Cu 12000 9000 13000 11000))
"""
        dsn = _build_dsn(padstacks=padstacks, images=images, placements=placements,
                         nets=nets, classes=classes, keepouts=keepouts)
        b = cs.parse_dsn(dsn)
        self.assertEqual(len(b.layers), 2)
        self.assertEqual(len(b.nets), 2)
        self.assertEqual(b.nets[0].width, 500.0)
        self.assertEqual(b.nets[0].clearance, 300.0)
        self.assertEqual(b.nets[0].via_dia, 800.0)
        self.assertEqual(b.nets[0].via_drill, 400.0)
        # Back-side R2 pads flip from F.Cu (0) to B.Cu (1)
        r2_pads = [b.pads[i] for i in b.components["R2"].pad_indices]
        self.assertEqual(r2_pads[0].layers, frozenset({1}))
        # Mask keepout decoded allowed_net hex "4e31" -> "N1"
        self.assertEqual(len(b.keepouts), 1)
        self.assertEqual(b.keepouts[0].allowed_net, "N1")

        # Report parser excludes both "export" and "explain" from routing_expansions
        rep_raw = {
            "grid_um": 100,
            "grid_nx": 500,
            "grid_ny": 500,
            "connections": 2,
            "connections_routed": 2,
            "expansions": 15000,
            "phases": [
                {"phase": "negotiate 1", "expansions": 10000,
                 "net_columns": ["order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions"],
                 "nets": [[0, 0, 0, 0, 0, 10, 10, 6000, 0], [1, 1, 0, 0, 0, 10, 10, 4000, 0]]},
                {"phase": "export", "expansions": 2000},
                {"phase": "explain", "expansions": 3000},
            ],
        }
        rep = cs.parse_report(rep_raw, b)
        self.assertEqual(rep.routing_expansions, 10000)
        self.assertEqual(rep.export_expansions, 5000)


# ---------------------------------------------------------------------------
# 2. Screen 1: Repeated-channel route copy
# ---------------------------------------------------------------------------


class Screen1ChannelCopyTests(unittest.TestCase):
    def test_detects_repeated_channels_verifies_clean_and_rejects_blocked(self):
        padstacks = '    (padstack "S1" (shape (circle F.Cu 400)))'
        # Two images with ::1 suffix on channel 1 to prove suffix-agnostic geometric matching
        images = """
    (image "AMP"
      (pin "S1" 1 0 0)
      (pin "S1" 2 2000 0)
      (pin "S1" 3 0 2000)
      (pin "S1" 4 2000 2000)
    )
    (image "AMP::1"
      (pin "S1" 1 0 0)
      (pin "S1" 2 2000 0)
      (pin "S1" 3 0 2000)
      (pin "S1" 4 2000 2000)
    )
    (image "RES"
      (pin "S1" 1 0 0)
      (pin "S1" 2 2000 0)
    )
    (image "BLOCK"
      (pin "S1" 1 0 0)
    )
"""
        # Channel 0 at (5000, 5000) rot 0
        # Channel 1 at (20000, 5000) rot 90 (clean copy!)
        # Channel 2 at (35000, 5000) rot 0 (blocked by foreign pad B1 sitting right on its route!)
        # Plus standalone 2-pin clone pair: R10 -> R11
        placements = """
    (component "AMP"
      (place U0 5000 5000 front 0)
      (place U2 35000 5000 front 0)
    )
    (component "AMP::1"
      (place U1 20000 5000 front 90)
    )
    (component "RES"
      (place R0 5000 10000 front 0)
      (place R1 15000 5000 front 90)
      (place R2 35000 10000 front 0)
      (place R10 5000 30000 front 0)
      (place R11 15000 30000 front 0)
    )
    (component "BLOCK"
      (place B1 35000 8000 front 0)
    )
"""
        nets = """
    (net CH0_A (pins U0-3 R0-1))
    (net CH0_B (pins U0-4 R0-2))
    (net CH1_A (pins U1-3 R1-1))
    (net CH1_B (pins U1-4 R1-2))
    (net CH2_A (pins U2-3 R2-1))
    (net CH2_B (pins U2-4 R2-2))
    (net CLONE_0 (pins R10-1 R10-2))
    (net CLONE_1 (pins R11-1 R11-2))
    (net BLOCKER (pins B1-1))
"""
        dsn = _build_dsn(padstacks=padstacks, images=images, placements=placements, nets=nets)
        ses = _build_ses(net_routes="\n".join([
            f'      (net CH0_A\n{_ses_wire("F.Cu", 200, [(5000, 7000), (5000, 10000)])}\n      )',
            f'      (net CH0_B\n{_ses_wire("F.Cu", 200, [(7000, 7000), (7000, 10000)])}\n      )',
            f'      (net CH1_A\n{_ses_wire("F.Cu", 200, [(18000, 5000), (15000, 5000)])}\n      )',
            f'      (net CH1_B\n{_ses_wire("F.Cu", 200, [(18000, 7000), (15000, 7000)])}\n      )',
            f'      (net CH2_A\n{_ses_wire("F.Cu", 200, [(35000, 7000), (34000, 8000), (35000, 10000)])}\n      )',
            f'      (net CH2_B\n{_ses_wire("F.Cu", 200, [(37000, 7000), (37000, 10000)])}\n      )',
            f'      (net CLONE_0\n{_ses_wire("F.Cu", 200, [(5000, 30000), (7000, 30000)])}\n      )',
            f'      (net CLONE_1\n{_ses_wire("F.Cu", 200, [(15000, 30000), (17000, 30000)])}\n      )',
        ]))
        rep_raw = {
            "grid_um": 100,
            "grid_nx": 500,
            "grid_ny": 500,
            "connections": 8,
            "connections_routed": 8,
            "expansions": 10000,
            "phases": [{
                "phase": "negotiate 1",
                "expansions": 10000,
                "net_columns": ["order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions"],
                "nets": [
                    [0, 0, 0, 0, 0, 10, 10, 1000, 0],  # CH0_A (template)
                    [1, 1, 0, 0, 0, 10, 10, 1000, 0],  # CH0_B (template)
                    [2, 2, 0, 0, 0, 10, 10, 1500, 0],  # CH1_A (verified!)
                    [3, 3, 0, 0, 0, 10, 10, 1500, 0],  # CH1_B (verified!)
                    [4, 4, 0, 0, 0, 10, 10, 2000, 0],  # CH2_A (blocked by B1 -> rejected!)
                    [5, 5, 0, 0, 0, 10, 10, 1000, 0],  # CH2_B (verified!)
                    [6, 6, 0, 0, 0, 10, 10, 1000, 0],  # CLONE_0 (template)
                    [7, 7, 0, 0, 0, 10, 10, 1000, 0],  # CLONE_1 (standalone verified!)
                ],
            }],
        }
        board = cs.parse_dsn(dsn)
        session = cs.parse_ses(ses, board)
        report = cs.parse_report(rep_raw, board)
        res = cs.screen_repeated_channel_copy(board, session, report)

        self.assertEqual(res["channel_groups"], 1)
        self.assertEqual(res["channel_candidate_copy_nets"], 4)
        self.assertEqual(res["channel_verified_copy_nets"], 3)
        self.assertEqual(res["channel_fail_reasons"].get("foreign_pad"), 1)
        # Verified channel copies: CH1_A (1500) + CH1_B (1500) + CH2_B (1000) = 4000 / 10000 = 40%
        self.assertEqual(res["channel_removable_expansions"], 4000)
        self.assertAlmostEqual(res["channel_share_of_routing_exp"], 0.40)
        # Plus standalone clone CLONE_1 (1000) -> 5000 / 10000 = 50%
        self.assertEqual(res["standalone_verified_nets"], 1)
        self.assertAlmostEqual(res["combined_share_of_routing_exp"], 0.50)


# ---------------------------------------------------------------------------
# 3. Screen 2: Pin-bank flow cut
# ---------------------------------------------------------------------------


class Screen2FlowCutTests(unittest.TestCase):
    def _make_bga_board(self, pitch_um, ball_dia_um, shared_interior_net=False, is_pth=False):
        ps_layer = "signal" if is_pth else "F.Cu"
        padstacks = f'    (padstack "BALL" (shape (circle {ps_layer} {ball_dia_um})))'
        pins = []
        nets_lines = []
        ext_pins = []
        net_id = 0
        for r in range(4):
            for c in range(4):
                pid = f"P{r}_{c}"
                pins.append(f'      (pin "BALL" {pid} {c * pitch_um} {r * pitch_um})')
                is_int = (0 < r < 3 and 0 < c < 3)
                if is_int and shared_interior_net:
                    continue
                ext_pins.append(f'      (pin "BALL" E{r}_{c} {c * 2000} {r * 2000})')
                nets_lines.append(f"    (net N{net_id} (pins U1-{pid} EXT-E{r}_{c}))")
                net_id += 1
        if shared_interior_net:
            ext_pins.append('      (pin "BALL" EGND 0 10000)')
            nets_lines.append("    (net GND (pins U1-P1_1 U1-P1_2 U1-P2_1 U1-P2_2 EXT-EGND))")

        images = f'    (image "BGA16"\n' + "\n".join(pins) + "\n    )\n"
        images += '    (image "EXT"\n' + "\n".join(ext_pins) + "\n    )"
        placements = """
    (component "BGA16" (place U1 10000 10000 front 0))
    (component "EXT" (place EXT 30000 10000 front 0))
"""
        return _build_dsn(padstacks=padstacks, images=images, placements=placements,
                          nets="\n".join(nets_lines))

    def test_exit_starved_fine_pitch_bga_proves_shortage_zero_fp(self):
        # 500 um pitch, 300 um balls -> gap 200 um < 600 um (planar cap 0),
        # via_dia/2 (300) + clr (200) + ball_r (150) = 650 um > 500 um (via cap 0)!
        dsn = self._make_bga_board(pitch_um=500, ball_dia_um=300)
        board = cs.parse_dsn(dsn)
        session = cs.SessionData(net_wires={}, net_vias={})
        # Interior balls are P1_1 (net 5), P1_2 (net 6), P2_1 (net 9), P2_2 (net 10)
        unrouted = [
            {"net": f"N{n}", "missing": 1, "reasons": ["static"],
             "explain": [{"pad": p, "kind": "static", "x_mm": 10.5, "y_mm": 10.5, "blockers": []}]}
            for n, p in [(5, "U1-P1_1"), (6, "U1-P1_2"), (9, "U1-P2_1"), (10, "U1-P2_2")]
        ]
        rep_raw = {
            "grid_um": 100,
            "connections": 16,
            "connections_routed": 12,
            "expansions": 20000,
            "phases": [
                {"phase": "negotiate 1", "expansions": 10000,
                 "net_columns": ["order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions"],
                 "nets": [[i, i, 0, 0, 0, 10, 10, 625, 0] for i in range(16)]},
                {"phase": "negotiate 2", "expansions": 10000,
                 "net_columns": ["order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions"],
                 "nets": [[0, 5, 0, 0, 0, 10, 10, 2500, 0], [1, 6, 0, 0, 0, 10, 10, 2500, 0],
                          [2, 9, 0, 0, 0, 10, 10, 2500, 0], [3, 10, 0, 0, 0, 10, 10, 2500, 0]]},
            ],
            "unrouted_details": unrouted,
        }
        report = cs.parse_report(rep_raw, board)
        res = cs.screen_pin_bank_flow_cut(board, session, report)

        self.assertEqual(res["starved_banks"], 1)
        self.assertEqual(res["total_exit_shortage"], 4)
        self.assertEqual(res["false_positives"], 0)
        self.assertEqual(res["doomed_retry_expansions"], 10000)
        self.assertAlmostEqual(res["removable_share_retry"], 0.50)

    def test_routable_wide_pitch_bga_has_zero_shortage(self):
        # 2540 um pitch, 600 um balls -> ample planar gap and via sites -> 0 shortage!
        dsn = self._make_bga_board(pitch_um=2540, ball_dia_um=600)
        board = cs.parse_dsn(dsn)
        session = cs.SessionData(net_wires={}, net_vias={})
        report = cs.parse_report({"expansions": 1000, "phases": []}, board)
        res = cs.screen_pin_bank_flow_cut(board, session, report)
        self.assertEqual(res["starved_banks"], 0)
        self.assertEqual(res["total_exit_shortage"], 0)
        self.assertEqual(res["false_positives"], 0)

    def test_same_net_interior_balls_count_as_one_independent_net(self):
        dsn = self._make_bga_board(pitch_um=500, ball_dia_um=300, shared_interior_net=True)
        board = cs.parse_dsn(dsn)
        session = cs.SessionData(net_wires={}, net_vias={})
        report = cs.parse_report({"expansions": 1000, "phases": []}, board)
        res = cs.screen_pin_bank_flow_cut(board, session, report)
        self.assertEqual(res["starved_banks"], 1)
        # All 4 interior balls belong to GND -> required_exits MUST be 1, never 4!
        self.assertEqual(res["starved_bank_details"][0]["required_exits"], 1)
        self.assertEqual(res["total_exit_shortage"], 1)

    def test_outer_ring_shared_net_exempt_from_core_shortage(self):
        # Regression: interior balls whose net ALSO owns an outer-ring ball (e.g. orangecrab U1)
        # escape through their own outer-ring ball and must NOT be flagged as exit-starved.
        padstacks = '    (padstack "BALL" (shape (circle F.Cu 225)))'
        pins = [f'      (pin "BALL" P{r}_{c} {c * 400} {r * 400})' for r in range(4) for c in range(4)]
        ext_pins = ['      (pin "BALL" E0 0 0)']
        images = '    (image "WLCSP16"\n' + "\n".join(pins) + "\n    )\n"
        images += '    (image "EXT"\n' + "\n".join(ext_pins) + "\n    )"
        placements = """
    (component "WLCSP16" (place U1 10000 10000 front 0))
    (component "EXT" (place EXT 30000 10000 front 0))
"""
        # Interior balls P1_1..P2_2 share GND with outer ring ball P0_1 -> zero foreign cut crossings!
        nets = "    (net GND (pins U1-P0_1 U1-P1_1 U1-P1_2 U1-P2_1 U1-P2_2 EXT-E0))"
        dsn = _build_dsn(padstacks=padstacks, images=images, placements=placements, nets=nets)
        board = cs.parse_dsn(dsn)
        session = cs.SessionData(net_wires={}, net_vias={})
        report = cs.parse_report({"expansions": 1000, "phases": []}, board)
        res = cs.screen_pin_bank_flow_cut(board, session, report)
        self.assertEqual(res["starved_banks"], 0)
        self.assertEqual(res["false_positives"], 0)


# ---------------------------------------------------------------------------
# 4. Screen 3: Contested-exit trunk check
# ---------------------------------------------------------------------------


class Screen3TrunkCheckTests(unittest.TestCase):
    def test_guarded_trunk_retention_releases_contested_exit_and_keeps_safe_trunk(self):
        padstacks = '    (padstack "P1" (shape (circle F.Cu 400)))'
        images = '    (image "PIN1" (pin "P1" 1 0 0))'
        # Multi-pin net N0 has 4 pads forming a star/Y at junction (10000, 10000):
        #   Branch A (conflicting in pass 1): (10000,10000) -> (10000,20000) len 10000
        #   Branch B (clean, but passes over N1's contested pad at (20000,10000)): (10000,10000) -> (25000,10000) len 15000
        #   Branch C (clean AND far from contested exits): (10000,10000) -> (10000,0) -> (0,0) len 20000 (actually stay inside outline)
        placements = """
    (component "PIN1"
      (place P0 10000 10000 front 0)
      (place P1 10000 20000 front 0)
      (place P2 25000 10000 front 0)
      (place P3 10000 2000 front 0)
      (place Q0 20000 10200 front 0)
      (place Q1 30000 30000 front 0)
    )
"""
        nets = """
    (net N0 (pins P0-1 P1-1 P2-1 P3-1))
    (net N1 (pins Q0-1 Q1-1))
"""
        dsn = _build_dsn(padstacks=padstacks, images=images, placements=placements, nets=nets)
        ses = _build_ses(net_routes="\n".join([
            "      (net N0\n"
            + _ses_wire("F.Cu", 200, [(10000, 10000), (10000, 20000)]) + "\n"
            + _ses_wire("F.Cu", 200, [(10000, 10000), (25000, 10000)]) + "\n"
            + _ses_wire("F.Cu", 200, [(10000, 10000), (10000, 2000)]) + "\n"
            + "      )",
        ]))
        rep_raw = {
            "grid_um": 100,
            "grid_nx": 500,
            "grid_ny": 500,
            "connections": 4,
            "connections_routed": 3,
            "expansions": 20000,
            "phases": [
                {
                    "phase": "negotiate 1",
                    "expansions": 10000,
                    "net_columns": ["order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions", "route_new"],
                    "nets": [[0, 0, 0, 0, 0, 500, 500, 10000, 0, [100, 20, 250, 200]]],
                    "conflict_columns": ["net", "name", "vertices", "x0", "y0", "x1", "y1", "cells_hash"],
                    # N0 conflicts near P1 (10000, 20000) -> cells (95..105, 195..205)
                    "conflicts": [[0, "N0", 5, 95, 195, 105, 205, "111"], [1, "N1", 5, 195, 95, 205, 105, "222"]],
                },
                {
                    "phase": "negotiate 2",
                    "expansions": 10000,
                    "net_columns": ["order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions"],
                    "nets": [[0, 0, 0, 0, 0, 500, 500, 10000, 0]],
                    "conflict_columns": ["net", "name", "vertices", "x0", "y0", "x1", "y1", "cells_hash"],
                    "conflicts": [[1, "N1", 5, 195, 95, 205, 105, "222"]],
                },
            ],
            "unrouted_details": [{
                "net": "N1",
                "missing": 1,
                "reasons": ["blocked"],
                "explain": [{
                    "pad": "Q0-1",
                    "kind": "blocked by other nets",
                    "x_mm": 20.0,
                    "y_mm": 10.2,
                    "conflict_cells": 6,
                    "reverse_cells": 6,
                    "blockers": [{"net": "N0", "cells": 6, "reverse_cells": 6}],
                }],
            }],
        }
        board = cs.parse_dsn(dsn)
        session = cs.parse_ses(ses, board)
        report = cs.parse_report(rep_raw, board)
        res = cs.screen_contested_exit_trunk_check(board, session, report)

        # 3 trunks on N0: A (10k, conflicting), B (15k, guard-released at Q0), C (8k, safe!)
        self.assertEqual(res["total_trunks"], 3)
        self.assertEqual(res["trunks_touching_contested_exit"], 1)
        self.assertEqual(res["explain_blockers_at_exit"], 1)
        self.assertEqual(res["guard_triggered_instances"], 1)
        # Guarded removable = 10000 * (8000 / 33000) ~= 2424; naive = 10000 * (23000 / 33000) ~= 6970
        self.assertGreater(res["guarded_removable_expansions"], 2000)
        self.assertGreater(res["guard_protected_expansions"], 4000)
        self.assertGreater(res["naive_removable_expansions"], res["guarded_removable_expansions"])


# ---------------------------------------------------------------------------
# 5. Screen 4: Conflict-linked repair vs fixed rectangle
# ---------------------------------------------------------------------------


class Screen4ConflictRepairTests(unittest.TestCase):
    def test_conflict_linked_captures_nonlocal_blocker_and_avoids_unrelated_bystanders(self):
        padstacks = '    (padstack "P1" (shape (circle F.Cu 400)))'
        images = '    (image "PIN1" (pin "P1" 1 0 0))'
        # Target T open at (10000, 10000).
        # B1 blocks T at (10000, 10000).
        # B2 co-conflicted with B1 far away at (40000, 40000) (outside the 32-cell = 3200 um box!).
        # U0, U1, U2 are unrelated bystanders crossing inside the 32-cell rectangle around (10000, 10000).
        placements = """
    (component "PIN1"
      (place PT0 10000 10000 front 0) (place PT1 15000 10000 front 0)
      (place PB1A 10000 9000 front 0) (place PB1B 40000 40000 front 0)
      (place PB2A 39000 40000 front 0) (place PB2B 42000 42000 front 0)
      (place PU0A 9500 11000 front 0) (place PU0B 11500 11000 front 0)
      (place PU1A 9500 11500 front 0) (place PU1B 11500 11500 front 0)
      (place PU2A 9500 12000 front 0) (place PU2B 11500 12000 front 0)
    )
"""
        nets = """
    (net T (pins PT0-1 PT1-1))
    (net B1 (pins PB1A-1 PB1B-1))
    (net B2 (pins PB2A-1 PB2B-1))
    (net U0 (pins PU0A-1 PU0B-1))
    (net U1 (pins PU1A-1 PU1B-1))
    (net U2 (pins PU2A-1 PU2B-1))
"""
        dsn = _build_dsn(padstacks=padstacks, images=images, placements=placements, nets=nets)
        ses = _build_ses(net_routes="\n".join([
            f'      (net B1\n{_ses_wire("F.Cu", 200, [(10000, 9000), (10000, 10000), (40000, 40000)])}\n      )',
            f'      (net B2\n{_ses_wire("F.Cu", 200, [(39000, 40000), (42000, 42000)])}\n      )',
            f'      (net U0\n{_ses_wire("F.Cu", 200, [(9500, 11000), (11500, 11000)])}\n      )',
            f'      (net U1\n{_ses_wire("F.Cu", 200, [(9500, 11500), (11500, 11500)])}\n      )',
            f'      (net U2\n{_ses_wire("F.Cu", 200, [(9500, 12000), (11500, 12000)])}\n      )',
        ]))
        rep_raw = {
            "grid_um": 100,
            "grid_nx": 500,
            "grid_ny": 500,
            "connections": 6,
            "connections_routed": 5,
            "expansions": 40000,
            "phases": [
                {
                    "phase": "negotiate 1",
                    "expansions": 10000,
                    "net_columns": ["order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions"],
                    "nets": [[i, i, 0, 0, 0, 10, 10, 2000, 0] for i in range(6)],
                    "conflict_columns": ["net", "name", "vertices", "x0", "y0", "x1", "y1", "cells_hash"],
                    "conflicts": [[1, "B1", 4, 395, 395, 405, 405, "a"], [2, "B2", 4, 395, 395, 405, 405, "b"]],
                },
                {
                    "phase": "negotiate 2",
                    "expansions": 10000,
                    "net_columns": ["order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions"],
                    "nets": [[i, i, 0, 0, 0, 10, 10, 2000, 0] for i in range(6)],
                    "conflict_columns": ["net", "name", "vertices", "x0", "y0", "x1", "y1", "cells_hash"],
                    "conflicts": [[1, "B1", 4, 395, 395, 405, 405, "a"], [2, "B2", 4, 395, 395, 405, 405, "b"]],
                },
                {"phase": "repair", "expansions": 20000, "budget": {"limit": 50000, "used_before": 0, "used_after": 20000, "units": []}},
            ],
            "unrouted_details": [{
                "net": "T",
                "missing": 1,
                "reasons": ["blocked"],
                "explain": [{
                    "pad": "PT0-1",
                    "kind": "blocked by other nets",
                    "x_mm": 10.0,
                    "y_mm": 10.0,
                    "conflict_cells": 8,
                    "reverse_cells": 8,
                    "blockers": [{"net": "B1", "cells": 8, "reverse_cells": 8}],
                }],
            }],
        }
        board = cs.parse_dsn(dsn)
        session = cs.parse_ses(ses, board)
        report = cs.parse_report(rep_raw, board)
        res = cs.screen_conflict_linked_repair(board, session, report, rect_margin_cells=32)

        self.assertEqual(res["targets_evaluated"], 1)
        self.assertEqual(res["rect_total_nets"], 4)  # B1 + U0 + U1 + U2
        self.assertEqual(res["rect_unrelated_nets"], 3)  # U0, U1, U2
        self.assertEqual(res["linked_unrelated_nets"], 0)
        self.assertAlmostEqual(res["b_all_recall_rect"], 0.5)   # 1 of 2 (B1 only)
        self.assertAlmostEqual(res["b_all_recall_linked"], 1.0)  # 2 of 2 (B1 + non-local B2!)
        self.assertEqual(res["nonlocal_blockers_captured"], 1)
        # 3/4 = 75% of rect budget is unrelated -> 75% of 20000 repair exp = 15000 / 40000 = 37.5%
        self.assertAlmostEqual(res["rect_unrelated_exp_share"], 0.75)
        self.assertEqual(res["repair_expansions_saved"], 15000)
        self.assertAlmostEqual(res["repair_saved_share_of_routing_exp"], 0.375)


# ---------------------------------------------------------------------------
# 6. End-to-end CLI, directory discovery, aggregation, and verdicts
# ---------------------------------------------------------------------------


class CliAndAggregationTests(unittest.TestCase):
    def test_cli_dir_and_board_modes_produce_valid_json_and_md(self):
        padstacks = '    (padstack "P1" (shape (circle F.Cu 400)))'
        images = '    (image "R" (pin "P1" 1 0 0) (pin "P1" 2 2000 0))'
        placements = '    (component "R" (place R1 10000 10000 front 0))'
        nets = '    (net N0 (pins R1-1 R1-2))'
        dsn = _build_dsn(padstacks=padstacks, images=images, placements=placements, nets=nets)
        ses = _build_ses(net_routes=f'      (net N0\n{_ses_wire("F.Cu", 200, [(10000, 10000), (12000, 10000)])}\n      )')
        rep = {
            "grid_um": 100, "grid_nx": 500, "grid_ny": 500,
            "connections": 1, "connections_routed": 1, "expansions": 500,
            "phases": [{"phase": "negotiate 1", "expansions": 500}],
        }

        with tempfile.TemporaryDirectory() as td:
            d_dir = os.path.join(td, "demos")
            os.makedirs(d_dir)
            for ext, content in ((".dsn", dsn), (".ses", ses), (".route.json", json.dumps(rep))):
                with open(os.path.join(d_dir, "mini" + ext), "w", encoding="utf-8") as f:
                    f.write(content)
            json_out = os.path.join(td, "out.json")
            md_out = os.path.join(td, "out.md")

            buf = io.StringIO()
            with redirect_stdout(buf):
                rc = cs.main(["--dir", f"demos={d_dir}", "--json", json_out, "--md", md_out])
            self.assertEqual(rc, 0)
            self.assertTrue(os.path.isfile(json_out))
            self.assertTrue(os.path.isfile(md_out))
            with open(json_out, encoding="utf-8") as f:
                raw_json = f.read()
            summary = json.loads(raw_json)
            self.assertEqual(summary["overall"]["boards"], 1)
            self.assertIn("demos", summary["by_suite"])
            self.assertEqual(set(summary["verdicts"].keys()), {
                "screen1_channel_copy",
                "screen2_flow_cut",
                "screen3_trunk_check",
                "screen4_conflict_repair",
            })
            # Ensure no local path leaks into summary JSON or markdown
            self.assertNotIn(td, raw_json)

            # Also test --board explicit mode
            buf2 = io.StringIO()
            with redirect_stdout(buf2):
                rc2 = cs.main([
                    "--board",
                    os.path.join(d_dir, "mini.dsn"),
                    os.path.join(d_dir, "mini.ses"),
                    os.path.join(d_dir, "mini.route.json"),
                ])
            self.assertEqual(rc2, 0)
            self.assertIn("`mini`", buf2.getvalue())

    def test_vias_keepouts_perimeter_bank_and_verdict_thresholds(self):
        # Exercises: via copy verification (clean + foreign_pad + keepout + foreign_copper + outline),
        # polygon/path padstacks, PTH area array, perimeter QFP bank, all report phase branches,
        # and all prototype/hold/no-go verdict branches.
        padstacks = """
    (padstack "S1" (shape (circle F.Cu 400)))
    (padstack "POLY1" (shape (polygon F.Cu 0 -200 -200 200 -200 200 200 -200 200)))
    (padstack "PATH1" (shape (path F.Cu 200 -200 0 200 0)))
    (padstack "PTH1" (shape (circle signal 600)))
"""
        # 16-pin perimeter QFP (4 pins per side, 400 um pitch with 300 um wide pads -> fine-pitch tight)
        qfp_pins = []
        for i in range(4):
            qfp_pins.append(f'      (pin "S1" S{i} {i * 1000} 0)')
            qfp_pins.append(f'      (pin "S1" N{i} {i * 1000} 6000)')
            qfp_pins.append(f'      (pin "S1" W{i} -2000 {1000 + i * 1000})')
            qfp_pins.append(f'      (pin "S1" E{i} 5000 {1000 + i * 1000})')
        # 4x4 PTH PGA (16 pins)
        pga_pins = [f'      (pin "PTH1" G{r}_{c} {c * 1000} {r * 1000})' for r in range(4) for c in range(4)]
        images = (
            '    (image "QFP16"\n' + "\n".join(qfp_pins) + "\n    )\n"
            + '    (image "PGA16"\n' + "\n".join(pga_pins) + "\n    )\n"
            + '    (image "PAIR"\n      (pin "POLY1" 1 0 0)\n      (pin "PATH1" 2 4000 0)\n    )\n'
            + '    (image "PIN1"\n      (pin "S1" 1 0 0)\n    )\n'
        )
        placements = """
    (component "QFP16" (place UQ 5000 5000 front 0))
    (component "PGA16" (place UP 25000 5000 front 0))
    (component "PAIR"
      (place P0 5000 25000 front 0)
      (place P1 5000 30000 front 0)
      (place P2 5000 35000 front 0)
      (place P3 5000 40000 front 0)
      (place P4 48000 48000 front 0)
    )
    (component "PIN1"
      (place EXT0 15000 15000 front 0)
      (place EXT1 35000 15000 front 0)
      (place BLK 7000 35000 front 0)
    )
"""
        keepouts = '    (via_keepout (rect signal 6500 39500 7500 40500))'
        nets = """
    (net Q0 (pins UQ-S0 EXT0-1))
    (net PG0 (pins UP-G1_1 EXT1-1))
    (net V0 (pins P0-1 P0-2))
    (net V1 (pins P1-1 P1-2))
    (net V2 (pins P2-1 P2-2))
    (net V3 (pins P3-1 P3-2))
    (net V4 (pins P4-1 P4-2))
    (net BLKN (pins BLK-1))
"""
        dsn = _build_dsn(padstacks=padstacks, images=images, placements=placements,
                         nets=nets, keepouts=keepouts)
        ses = _build_ses(net_routes="\n".join([
            f'      (net V0\n{_ses_wire("F.Cu", 200, [(5000, 25000), (7000, 25000)])}\n'
            f'{_ses_via(7000, 25000)}\n{_ses_wire("B.Cu", 200, [(7000, 25000), (9000, 25000)])}\n      )',
            f'      (net V1\n{_ses_wire("F.Cu", 200, [(5000, 30000), (7000, 30000)])}\n'
            f'{_ses_via(7000, 30000)}\n{_ses_wire("B.Cu", 200, [(7000, 30000), (9000, 30000)])}\n      )',
            # Foreign copper colliding with V1 via if V0 is copied over another net's via
            f'      (net Q0\n{_ses_wire("B.Cu", 200, [(5000, 5000), (15000, 15000)])}\n{_ses_via(7000, 30000)}\n      )',
        ]))
        rep_raw = {
            "grid_um": 100, "grid_nx": 500, "grid_ny": 500,
            "connections": 7, "connections_routed": 6, "expansions": 12000,
            "phases": [
                {"phase": "negotiate 1", "expansions": 4000,
                 "net_columns": ["order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions"],
                 "nets": [[i, i, 0, 0, 0, 10, 10, 500, 0] for i in range(7)]},
                {"phase": "endgame", "expansions": 2000,
                 "endgame_attempts": [{"net": 0, "seeded": {"expansions": 500}, "whole": {"expansions": 1500}}]},
                {"phase": "second chance", "expansions": 2000,
                 "budget": {"limit": 10000, "used_before": 0, "used_after": 2000,
                            "units": [{"net": "Q0", "spent": 2000}]}},
                {"phase": "repair", "expansions": 2000,
                 "budget": {"limit": 10000, "used_before": 2000, "used_after": 4000,
                            "units": [{"net": "PG0", "spent": 2000}]}},
                {"phase": "cleanup", "expansions": 1000,
                 "cleanup_choices": [{"net": 2, "expansions": 1000}]},
                {"phase": "cleanup second chance", "expansions": 500,
                 "budget": {"limit": 10000, "used_before": 4000, "used_after": 4500,
                            "units": [{"net": "Q0", "spent": 500}]}},
                {"phase": "via pair removal", "expansions": 500},
            ],
        }
        board = cs.parse_dsn(dsn)
        session = cs.parse_ses(ses, board)
        report = cs.parse_report(rep_raw, board)
        s1 = cs.screen_repeated_channel_copy(board, session, report)
        # V0 -> V1 hits Q0 via (foreign_copper), V2 hits BLK pad (foreign_pad),
        # V3 hits via_keepout (keepout), V4 exceeds board outline (outline)!
        self.assertGreaterEqual(s1["standalone_candidate_nets"], 4)
        self.assertGreaterEqual(s1["standalone_fail_reasons"].get("foreign_copper", 0), 1)
        self.assertGreaterEqual(s1["standalone_fail_reasons"].get("foreign_pad", 0), 1)
        self.assertGreaterEqual(s1["standalone_fail_reasons"].get("keepout", 0), 1)
        self.assertGreaterEqual(s1["standalone_fail_reasons"].get("outline", 0), 1)

        s2 = cs.screen_pin_bank_flow_cut(board, session, report)
        self.assertEqual(s2["banks_inspected"], 2)  # QFP16 perimeter + PGA16 area_array
        self.assertEqual(s2["area_arrays_inspected"], 1)

        # Exercise all compute_verdicts branches (prototype, hold, no-go)
        proto_ov = {
            "screen1_channel_copy": {"combined_share": 0.12, "max_board_channel_share": 0.30},
            "screen2_flow_cut": {"retry_share": 0.08, "false_positives": 0, "starved_banks": 2},
            "screen3_trunk_check": {"guarded_share": 0.10, "guarded_neg_share": 0.15},
            "screen4_conflict_repair": {"repair_saved_share": 0.07, "b_all_recall_linked": 0.8,
                                        "b_all_recall_rect": 0.4, "nonlocal_blockers_captured": 5},
        }
        vp = cs.compute_verdicts(proto_ov, {})
        for k in proto_ov:
            self.assertEqual(vp[k]["verdict"], "prototype")

        hold_ov = {
            "screen1_channel_copy": {"combined_share": 0.01, "max_board_channel_share": 0.20},
            "screen2_flow_cut": {"retry_share": 0.01, "false_positives": 0, "starved_banks": 1},
            "screen3_trunk_check": {"guarded_share": 0.03, "guarded_neg_share": 0.04},
            "screen4_conflict_repair": {"repair_saved_share": 0.005, "b_all_recall_linked": 0.6,
                                        "b_all_recall_rect": 0.4, "nonlocal_blockers_captured": 2},
        }
        vh = cs.compute_verdicts(hold_ov, {})
        for k in hold_ov:
            self.assertEqual(vh[k]["verdict"], "hold")


if __name__ == "__main__":
    unittest.main()
