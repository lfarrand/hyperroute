#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for Plan item 195 repeated-channel placement macros in tools/placement_eval.py."""
import io
import json
import os
import re
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import placement_eval as pe  # noqa: E402


def _permute_pcb_footprints(pcb_text):
    """Reverse the order of top-level (footprint ...) blocks to test permutation invariance."""
    board = pe.parse_kicad_pcb(pcb_text)
    spans = [fp.node_span for fp in board.footprints]
    blocks = [pcb_text[a:b] for a, b in spans]
    blocks.reverse()
    edits = [(a, b, blk) for (a, b), blk in zip(spans, blocks)]
    return pe._apply_span_edits(pcb_text, edits)


def _deterministic_mock_runner(candidate_id, pcb_text):
    """Deterministic routing scorer stub computing proxy-derived wirelength and vias."""
    proxies = pe.compute_placement_proxies(pcb_text)
    hpwl = proxies["proxy_hpwl_mm"]
    # Simulate trade-off: hard mode has longest tracks but fewest vias; free has shortest tracks, more vias.
    if candidate_id.endswith("_hard"):
        wl = round(hpwl * 1.18, 4)
        vias = 4
    elif candidate_id.endswith("_soft"):
        wl = round(hpwl * 1.12, 4)
        vias = 6
    else:
        wl = round(hpwl * 1.05, 4)
        vias = 10
    return {
        "execution_status": "ok",
        "kicad_drc_baseline": 0,
        "kicad_drc_total": 0,
        "kicad_drc_new": 0,
        "kicad_unconnected": 0,
        "connections_routed": 35,
        "connections_total": 35,
        "unrouted": 0,
        "vias": vias,
        "total_wirelength_mm": wl,
        "expansions": 4000,
        "previously_connected_preserved": True,
        "routable_nets": 35,
        "clean_nets": 35,
        "total_pad_groups": 35,
        "clean_pad_groups": 35,
    }


class TestChannelArrays(unittest.TestCase):
    def test_16ch_discovery_and_permutation_invariance(self):
        fix = pe.build_channel_array_fixture(num_channels=16, layout="row")
        arrays = pe.discover_channel_arrays_from_pcb(fix["pcb_text"], min_channels=4)
        self.assertEqual(len(arrays), 1)
        arr = arrays[0]
        self.assertEqual(len(arr["slices"]), 16)
        self.assertEqual(len(arr["roles"]), 2)
        self.assertEqual([r["role"] for r in arr["roles"]], ["d", "r"])
        for k, sl in enumerate(arr["slices"]):
            self.assertEqual(sl["channel"], k)
            self.assertEqual(sl["anchor_ref"], "U1")
            self.assertEqual(sl["anchor_pin"], str(k + 1))
            self.assertEqual(sl["refs"], [f"D{k + 1}", f"R{k + 1}"])

        permuted = _permute_pcb_footprints(fix["pcb_text"])
        arrays_perm = pe.discover_channel_arrays_from_pcb(permuted, min_channels=4)
        self.assertEqual(arrays_perm, arrays)

        anchored = pe.discover_channel_arrays_from_pcb(
            fix["pcb_text"], min_channels=4, anchor_ref="U1"
        )
        self.assertEqual(anchored, arrays)
        self.assertEqual(
            pe.discover_channel_arrays_from_pcb(fix["pcb_text"], min_channels=4, anchor_ref="NO_SUCH"),
            [],
        )

    def test_hard_row_and_grid_alignment_and_zero_overlaps(self):
        fix_row = pe.build_channel_array_fixture(num_channels=16, layout="row", pitch_x_mm=3.2)
        placed_row = pe.place_channel_array_modes(fix_row["pcb_text"])
        al_hard = placed_row["alignment"]["hard"]
        self.assertTrue(al_hard["collinear_y_ok"])
        self.assertTrue(al_hard["uniform_rotation_ok"])
        self.assertTrue(al_hard["fixed_offset_ok"])
        self.assertTrue(al_hard["pitch_exact_ok"])
        self.assertEqual(al_hard["courtyard_overlaps"], 0)
        self.assertEqual(al_hard["max_slot_error_mm"], 0.0)

        # Verify exact collinear y and R_k inline offset on parsed hard PCB.
        b_hard = pe.parse_kicad_pcb(placed_row["mode_pcbs"]["hard"])
        y0 = b_hard.footprints_by_ref["D1"].y_mm
        for k in range(16):
            dk = b_hard.footprints_by_ref[f"D{k + 1}"]
            rk = b_hard.footprints_by_ref[f"R{k + 1}"]
            self.assertAlmostEqual(dk.y_mm, y0, places=4)
            self.assertAlmostEqual(dk.angle_deg, 90.0, places=4)
            self.assertAlmostEqual(rk.angle_deg, 90.0, places=4)
            self.assertAlmostEqual(rk.x_mm - dk.x_mm, 0.0, places=4)
            self.assertAlmostEqual(rk.y_mm - dk.y_mm, -4.5, places=4)

        # 2D 4x4 grid check.
        fix_grid = pe.build_channel_array_fixture(
            num_channels=16, layout="grid", columns=4, pitch_x_mm=4.0, pitch_y_mm=9.0
        )
        arr_grid = pe.discover_channel_arrays_from_pcb(
            fix_grid["pcb_text"], layout="grid", columns=4, pitch_x_mm=4.0, pitch_y_mm=9.0
        )[0]
        placed_grid = pe.place_channel_array_modes(
            fix_grid["pcb_text"], array_spec=arr_grid, origin_mm=(30.0, 30.0)
        )
        al_grid = placed_grid["alignment"]["hard"]
        self.assertTrue(al_grid["uniform_rotation_ok"])
        self.assertTrue(al_grid["fixed_offset_ok"])
        self.assertTrue(al_grid["pitch_exact_ok"])
        self.assertEqual(al_grid["courtyard_overlaps"], 0)

    def test_free_soft_hard_comparison_and_deltas(self):
        res = pe.run_channel_array_eval(
            num_channels=16,
            layout="row",
            route_runner=_deterministic_mock_runner,
        )
        self.assertEqual(res["schema_version"], 1)
        self.assertEqual(res["experiment"], "channel_array_modes")
        deltas = res["mode_deltas_vs_free"]
        self.assertEqual(set(deltas.keys()), {"free", "soft", "hard"})
        self.assertEqual(deltas["free"]["hpwl_delta_vs_free_mm"], 0.0)
        self.assertEqual(deltas["free"]["routed_wirelength_delta_vs_free_mm"], 0.0)
        self.assertEqual(deltas["free"]["routed_vias_delta_vs_free"], 0)
        # Hard mode exposes longer wirelength and fewer vias than free mode.
        self.assertGreater(deltas["hard"]["routed_wirelength_delta_vs_free_mm"], 0.0)
        self.assertLess(deltas["hard"]["routed_vias_delta_vs_free"], 0)
        self.assertTrue(deltas["hard"]["alignment"]["collinear_y_ok"])
        self.assertEqual(deltas["hard"]["alignment"]["courtyard_overlaps"], 0)
        self.assertIn("channel_array_hard", res["markdown"])

    def test_error_paths_and_cli_subcommand(self):
        with self.assertRaises(pe.PlacementEvalError):
            pe.compare_channel_array_modes({"free": {}})
        with self.assertRaises(pe.PlacementEvalError):
            pe.place_channel_array_modes(
                pe.build_channel_array_fixture(num_channels=4)["pcb_text"],
                modes=("bogus",),
            )

        # CLI channel-array subcommand via monkeypatched run_channel_array_eval.
        orig = pe.run_channel_array_eval
        try:
            pe.run_channel_array_eval = lambda **kw: {
                "schema_version": 1,
                "experiment": "channel_array_modes",
                "channels": kw.get("num_channels"),
                "markdown": "## stub\n",
            }
            buf = io.StringIO()
            with redirect_stdout(buf):
                rc = pe.main(["channel-array", "--channels", "16", "--layout", "row"])
            self.assertEqual(rc, 0)
            out = json.loads(buf.getvalue())
            self.assertEqual(out["channels"], 16)
        finally:
            pe.run_channel_array_eval = orig


if __name__ == "__main__":
    unittest.main()
