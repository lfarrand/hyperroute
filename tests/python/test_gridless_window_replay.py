#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/gridless_window_replay.py (Step R2)."""

import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import gridless_window_replay as r2  # noqa: E402


def make_grid(nl: int, w: int, h: int, fill: str = "1"):
    return [[[fill] * w for _ in range(h)] for _ in range(nl)]


def finalize_grid(grid):
    return [["".join(row) for row in layer] for layer in grid]


def make_window(
    *,
    window_id: str = "syn_test",
    bucket: str = "open",
    nl: int = 2,
    w: int = 24,
    h: int = 16,
    grid=None,
    via_legal=None,
    blocked_edges=None,
    sources=None,
    targets=None,
    forbid_vias: bool = False,
    via_cost: float = 8.0,
    bend_cost: float = 0.2,
    via_spacing_um: float = 300.0,
    grid_step_um: float = 100.0,
) -> r2.WindowSpec:
    if grid is None:
        grid = make_grid(nl, w, h, "1")
    if isinstance(grid[0][0], list):
        grid_str = finalize_grid(grid)
    else:
        grid_str = grid
    if via_legal is None:
        via_str = ["1" * w for _ in range(h)]
    elif isinstance(via_legal[0], list):
        via_str = ["".join(r) for r in via_legal]
    else:
        via_str = via_legal
    return r2.WindowSpec(
        window_id=window_id,
        board="synthetic",
        bucket=bucket,
        phase="unit",
        net_name="NET_A",
        width=w,
        height=h,
        nl=nl,
        grid_step_um=grid_step_um,
        track_width_um=200.0,
        clearance_um=150.0,
        via_diam_um=600.0,
        via_drill_um=300.0,
        via_spacing_um=via_spacing_um,
        via_cost=via_cost,
        bend_cost=bend_cost,
        forbid_vias=forbid_vias,
        free_grid=grid_str,
        via_legal=via_str,
        blocked_edges=set(blocked_edges or ()),
        sources=list(sources if sources is not None else [(0, 1, 1)]),
        targets=list(targets if targets is not None else [(0, w - 2, h - 2)]),
    )


class HelperAndVerifierTests(unittest.TestCase):
    def test_direction_bend_octile_and_batch_stats(self):
        self.assertEqual(r2.direction_of_step(0, 0), r2.DIR_NONE)
        self.assertEqual(r2.direction_of_step(5, 0), 0)
        self.assertEqual(r2.direction_of_step(4, 4), 1)
        self.assertEqual(r2.direction_of_step(-3, 3), 3)
        self.assertEqual(r2.direction_of_step(2, 1), -1)

        self.assertEqual(r2.bend_penalty(r2.DIR_NONE, 0, 0.2), 0.0)
        self.assertEqual(r2.bend_penalty(0, 0, 0.2), 0.0)
        self.assertAlmostEqual(r2.bend_penalty(0, 1, 0.2), 0.2)
        self.assertAlmostEqual(r2.bend_penalty(0, 2, 0.2), 0.4)
        self.assertAlmostEqual(r2.bend_penalty(0, 3, 0.2), 1.6)
        self.assertAlmostEqual(r2.octile_distance(0, 0, 3, 5), 2.0 + 3.0 * r2.SQRT2)

        empty = r2.summarize_batch_sizes([])
        self.assertEqual(empty["count"], 0)
        self.assertEqual(empty["max"], 0)
        stats = r2.summarize_batch_sizes([4, 8, 8, 12, 20])
        self.assertEqual(stats["min"], 4)
        self.assertEqual(stats["p50"], 8.0)
        self.assertEqual(stats["max"], 20)
        self.assertAlmostEqual(stats["mean"], 10.4)

    def test_verify_path_accepts_legal_and_rejects_every_violation_kind(self):
        win = make_window(
            nl=2,
            w=12,
            h=8,
            sources=[(0, 1, 1)],
            targets=[(0, 10, 1)],
            via_spacing_um=400.0,
            grid_step_um=100.0,
            blocked_edges={(0, 3, 1, 0), (0, 4, 1, 4)},
        )
        # Legal path: step to (2,1), via to layer 1, run to (8,1), via back to layer 0, run to (10,1)
        legal = [(0, 1, 1), (0, 2, 1), (1, 2, 1), (1, 8, 1), (0, 8, 1), (0, 10, 1)]
        v_ok = r2.verify_path(win, legal)
        self.assertTrue(v_ok.ok, v_ok.reason)
        self.assertEqual(v_ok.vias, 2)
        self.assertGreater(v_ok.length_cells, 8.0)

        # Empty / wrong start / wrong end
        self.assertFalse(r2.verify_path(win, []).ok)
        self.assertFalse(r2.verify_path(win, [(0, 2, 1), (0, 10, 1)]).ok)
        self.assertFalse(r2.verify_path(win, [(0, 1, 1), (0, 9, 1)]).ok)

        # Blocked exact edge on layer 0 at x=3->4
        v_be = r2.verify_path(win, [(0, 1, 1), (0, 10, 1)])
        self.assertFalse(v_be.ok)
        self.assertIn("blocked edge", v_be.reason)

        # Non-octilinear jump
        v_no = r2.verify_path(win, [(0, 1, 1), (0, 4, 2), (0, 10, 1)])
        self.assertFalse(v_no.ok)
        self.assertIn("non-octilinear", v_no.reason)

        # Layer jump that also changes xy
        v_lj = r2.verify_path(win, [(0, 1, 1), (1, 2, 1), (0, 10, 1)])
        self.assertFalse(v_lj.ok)
        self.assertIn("layer jump moved xy", v_lj.reason)

        # Via spacing violation: two vias only 200 um apart (< 400 um)
        v_sp = r2.verify_path(win, [(0, 1, 1), (0, 2, 1), (1, 2, 1), (1, 4, 1), (0, 4, 1), (0, 10, 1)])
        self.assertFalse(v_sp.ok)
        self.assertIn("via spacing", v_sp.reason)

        # Illegal via site
        via_no = ["0" * 12 for _ in range(8)]
        win_nv = make_window(nl=2, w=12, h=8, via_legal=via_no, sources=[(0, 1, 1)], targets=[(0, 10, 1)])
        self.assertIn("illegal via site", r2.verify_path(win_nv, legal).reason)

        # forbid_vias
        win_fv = make_window(nl=2, w=12, h=8, forbid_vias=True, sources=[(0, 1, 1)], targets=[(0, 10, 1)])
        self.assertIn("forbid_vias", r2.verify_path(win_fv, legal).reason)

        # Blocked start or via destination
        g_blk = make_grid(2, 12, 8, "1")
        g_blk[0][1][1] = "0"
        win_bs = make_window(nl=2, w=12, h=8, grid=g_blk, sources=[(0, 1, 1)], targets=[(0, 10, 1)])
        self.assertIn("start cell", r2.verify_path(win_bs, [(0, 1, 1), (0, 10, 1)]).reason)

        g_vblk = make_grid(2, 12, 8, "1")
        g_vblk[1][1][2] = "0"
        win_vd = make_window(nl=2, w=12, h=8, grid=g_vblk, sources=[(0, 1, 1)], targets=[(0, 10, 1)])
        self.assertIn("via destination", r2.verify_path(win_vd, legal).reason)

    def test_window_spec_roundtrip(self):
        win = make_window(nl=2, w=10, h=8, blocked_edges={(0, 2, 2, 0)})
        raw = win.to_dict()
        restored = r2.WindowSpec.from_dict(raw)
        self.assertEqual(restored.window_id, win.window_id)
        self.assertEqual(restored.width, 10)
        self.assertIn((0, 2, 2, 0), restored.blocked_edges)
        self.assertIn((0, 3, 2, 4), restored.blocked_edges)
        self.assertEqual(restored.blocked_ratio, 0.0)
        self.assertEqual(restored.foreign_copper_ratio, 0.0)
        self.assertEqual(restored.via_legal_ratio, 1.0)


class OpenCongestedAndMultiLayerReplayTests(unittest.TestCase):
    def test_open_window_cuts_decisions_and_verifies_both_arms(self):
        # 40x24 open window with one small static pad island in the center
        g = make_grid(2, 40, 24, "1")
        for y in range(9, 15):
            for x in range(18, 22):
                g[0][y][x] = "0"
                g[1][y][x] = "0"
        win = make_window(
            window_id="open_island",
            bucket="open",
            nl=2,
            w=40,
            h=24,
            grid=g,
            sources=[(0, 2, 12)],
            targets=[(0, 37, 12)],
        )
        res = r2.replay_window(win)
        self.assertTrue(res["grid_astar"]["verified"])
        self.assertTrue(res["line_exploration"]["verified"])
        self.assertTrue(res["expansion_rectangles"]["verified"])
        # Both gridless arms should make fewer search decisions than Grid A* on open space
        self.assertLess(res["line_exploration"]["decisions"], res["grid_astar"]["decisions"])
        self.assertLess(res["expansion_rectangles"]["decisions"], res["grid_astar"]["decisions"])
        self.assertGreater(res["line_exploration"]["long_segments_accepted"], 0)
        # Construction cost must be explicitly charged and non-zero
        self.assertGreater(res["expansion_rectangles"]["construction_total_work"], 0)
        self.assertGreater(res["copper_invalidation"]["rebuild_total_work"], 0)
        self.assertEqual(res["copper_invalidation"]["line_exploration_invalidation_work"], 0)

    def test_multilayer_wall_forces_legal_via_hops_in_both_arms(self):
        # Solid wall on layer 0 at x=12, solid wall on layer 1 at x=4..6 (away from x=12),
        # forcing a hop from layer 0 -> layer 1 -> layer 0 across legal via sites.
        g = make_grid(2, 26, 14, "1")
        for y in range(14):
            g[0][y][12] = "0"
            g[0][y][13] = "0"
        # Restrict via sites to two narrow legal bands at x=6 and x=20
        vias = [["0"] * 26 for _ in range(14)]
        for y in range(3, 11):
            vias[y][6] = "1"
            vias[y][20] = "1"
        win = make_window(
            window_id="ml_wall",
            bucket="congested_hard",
            nl=2,
            w=26,
            h=14,
            grid=g,
            via_legal=vias,
            sources=[(0, 2, 7)],
            targets=[(0, 23, 7)],
            via_spacing_um=500.0,
        )
        res = r2.replay_window(win)
        for arm in ("grid_astar", "line_exploration", "expansion_rectangles"):
            self.assertTrue(res[arm]["verified"], f"{arm} failed: {res[arm]['verify_reason']}")
            self.assertEqual(res[arm]["vias"], 2)

    def test_congested_narrow_slot_rejects_wide_portal_and_triggers_grid_fallback(self):
        # Wall with a 1-cell-wide gap at y=6. With min_portal_cells=2, Arm 2 must reject
        # the 1-cell portal and invoke Grid A* fallback, charging fallback work explicitly.
        g = make_grid(1, 22, 13, "1")
        for y in range(13):
            if y != 6:
                g[0][y][10] = "2"  # foreign copper wall
                g[0][y][11] = "2"
        win = make_window(
            window_id="narrow_slot",
            bucket="congested_hard",
            nl=1,
            w=22,
            h=13,
            grid=g,
            forbid_vias=True,
            sources=[(0, 2, 6)],
            targets=[(0, 19, 6)],
        )
        res = r2.replay_window(win, min_portal_cells=2)
        self.assertTrue(res["grid_astar"]["verified"])
        self.assertTrue(res["line_exploration"]["verified"])
        self.assertTrue(res["expansion_rectangles"]["verified"])
        self.assertGreater(res["expansion_rectangles"]["narrow_slot_rejections"], 0)
        self.assertTrue(res["expansion_rectangles"]["fallback_used"])
        self.assertGreater(res["expansion_rectangles"]["fallback_decisions"], 0)
        self.assertGreater(res["expansion_rectangles"]["fallback_checks"], 0)

    def test_diagonal_only_corner_squeeze_and_blocked_edges(self):
        # Two free quadrants touching only diagonally through (6,4)->(7,5), plus a blocked
        # edge on the other potential opening.
        g = make_grid(1, 14, 10, "1")
        for y in range(10):
            if y >= 5:
                g[0][y][6] = "0"
            if y <= 4:
                g[0][y][7] = "0"
        win = make_window(
            window_id="diag_squeeze",
            bucket="congested_hard",
            nl=1,
            w=14,
            h=10,
            grid=g,
            forbid_vias=True,
            sources=[(0, 2, 2)],
            targets=[(0, 11, 7)],
        )
        res = r2.replay_window(win)
        self.assertTrue(res["grid_astar"]["verified"])
        self.assertTrue(res["line_exploration"]["verified"])
        self.assertTrue(res["expansion_rectangles"]["verified"])
        # Orthogonal rooms cannot bridge a diagonal-only corner without fallback
        self.assertTrue(res["expansion_rectangles"]["fallback_used"])

    def test_unroutable_and_empty_source_target_edge_cases(self):
        g = make_grid(1, 10, 10, "1")
        for y in range(10):
            g[0][y][5] = "0"
        blocked = make_window(nl=1, w=10, h=10, grid=g, forbid_vias=True, sources=[(0, 1, 5)], targets=[(0, 8, 5)])
        self.assertFalse(r2.run_grid_astar(blocked)["found"])
        self.assertFalse(r2.run_line_exploration(blocked)["found"])
        self.assertFalse(r2.run_expansion_rectangles(blocked)["found"])

        empty = make_window(nl=1, w=8, h=8, sources=[], targets=[])
        self.assertFalse(r2.run_grid_astar(empty)["found"])
        self.assertFalse(r2.run_line_exploration(empty)["found"])
        self.assertFalse(r2.run_expansion_rectangles(empty)["found"])

        g_bt = make_grid(1, 8, 8, "1")
        g_bt[0][7][7] = "0"
        blk_tgt = make_window(nl=1, w=8, h=8, grid=g_bt, sources=[(0, 0, 0)], targets=[(0, 7, 7)])
        self.assertFalse(r2.run_grid_astar(blk_tgt)["found"])
        self.assertFalse(r2.run_line_exploration(blk_tgt)["found"])

    def test_copper_invalidation_only_rebuilds_intersected_rooms(self):
        # Two separated vertical halls on layer 0 divided by a permanent wall at x=12,
        # so adding a conflicting trace in the left hall should leave the right hall untouched.
        g = make_grid(1, 26, 12, "1")
        for y in range(12):
            g[0][y][12] = "0"
        win = make_window(
            window_id="two_halls",
            nl=1,
            w=26,
            h=12,
            grid=g,
            forbid_vias=True,
            sources=[(0, 1, 6)],
            targets=[(0, 10, 6)],
        )
        decomp = r2.build_room_decomposition(win)
        self.assertEqual(len(decomp.rooms), 2)
        inv = r2.measure_copper_invalidation(win, decomp, [(0, 6, 2, 6, 9)])
        self.assertEqual(inv["rooms_before"], 2)
        self.assertEqual(inv["rooms_invalidated"], 1)
        self.assertGreater(inv["new_rooms_created"], 1)
        self.assertGreater(inv["rebuild_total_work"], 0)
        self.assertLess(inv["rebuild_fraction_of_initial_build"], 1.0)


class VerdictsAndCLITests(unittest.TestCase):
    def test_verdicts_r7_no_go_and_go_trigger_and_cli(self):
        self.assertEqual(r2.compute_verdicts([])["step_r7_gpu_trigger"], "no_data")

        win = make_window(window_id="cli_open", nl=2, w=20, h=14, sources=[(0, 1, 7)], targets=[(0, 18, 7)])
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            wpath = td_path / "w1.json"
            wpath.write_text(json.dumps(win.to_dict()), encoding="utf-8")
            out_json = td_path / "out.json"
            out_md = td_path / "out.md"

            # Missing args -> exit 2
            self.assertEqual(r2.main([]), 2)

            # Valid CLI run via --windows-dir
            rc = r2.main(["--windows-dir", str(td_path), "--out-json", str(out_json), "--out-md", str(out_md)])
            self.assertEqual(rc, 0)
            data = json.loads(out_json.read_text(encoding="utf-8"))
            self.assertTrue(data["summary"]["all_paths_verified"])
            self.assertEqual(data["summary"]["step_r7_gpu_trigger"]["verdict"], "NO-GO")
            self.assertFalse(data["summary"]["step_r7_gpu_trigger"]["open_r7"])
            md = out_md.read_text(encoding="utf-8")
            self.assertIn("`cli_open`", md)
            self.assertIn("PASS", md)

            # Synthetic trigger check: if batch_per_decision max >= 1024, R7 opens as GO
            fake = json.loads(json.dumps(data["windows"][0]))
            fake["line_exploration"]["batch_per_decision"]["max"] = 2048
            go_verdict = r2.compute_verdicts([fake])
            self.assertTrue(go_verdict["step_r7_gpu_trigger"]["open_r7"])
            self.assertEqual(go_verdict["step_r7_gpu_trigger"]["verdict"], "GO")


if __name__ == "__main__":
    unittest.main()
