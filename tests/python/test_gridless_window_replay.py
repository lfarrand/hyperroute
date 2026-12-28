#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/gridless_window_replay.py (Step R2)."""

import hashlib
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


def _write_synthetic_dsn(
    path: Path,
    *,
    pad_a: tuple,
    pad_b: tuple,
    keepout_polys: list,
    width_um: float = 200.0,
    clearance_um: float = 150.0,
) -> None:
    """Write a minimal single-layer Specctra DSN file in um."""
    def pt(x: float, y: float) -> str:
        return f"{x:.2f} {y:.2f}"

    ko_lines = []
    for poly in keepout_polys:
        coords = " ".join(pt(x, y) for x, y in poly)
        ko_lines.append(f'    (keepout "" (polygon F.Cu 0 {coords}))')
    ko_block = "\n".join(ko_lines)
    text = f"""(pcb item240_syn.dsn
  (parser
    (string_quote ")
    (space_in_quoted_tokens on)
    (host_cad "KiCad")
    (host_version "10.0.9")
  )
  (resolution um 10)
  (unit um)
  (structure
    (layer F.Cu (type signal) (property (index 0)))
    (boundary (path pcb 0 0 0 20000 0 20000 20000 0 20000 0 0))
{ko_block}
    (rule (width {width_um:.2f}) (clearance {clearance_um:.2f}))
  )
  (placement
    (component pad_img
      (place J1 {pt(*pad_a)} front 0)
      (place J2 {pt(*pad_b)} front 0)
    )
  )
  (library
    (image pad_img
      (pin RoundPad 1 0 0)
    )
    (padstack RoundPad
      (shape (circle F.Cu 400))
      (attach off)
    )
  )
  (network
    (net SIG (pins J1-1 J2-1))
    (net OBS)
    (class kicad_default SIG OBS
      (rule (width {width_um:.2f}) (clearance {clearance_um:.2f}))
    )
  )
  (wiring)
)
"""
    path.write_text(text, encoding="utf-8")


def _write_blocking_ses(path: Path, x_um: float = 8000.0) -> None:
    """Write a minimal Specctra SES file with a foreign vertical track blocking x_um."""
    x = int(round(x_um * 10))
    text = f"""(session item240_syn.ses
  (base_design item240_syn.dsn)
  (routes
    (resolution um 10)
    (parser (string_quote "))
    (library_out)
    (network_out
      (net OBS
        (wire (path F.Cu 3000 {x} 5000 {x} 195000))
      )
    )
  )
)
"""
    path.write_text(text, encoding="utf-8")


class Item240FreeAngleTests(unittest.TestCase):
    def _verifier(self) -> Path:
        exe = os.environ.get("KR_VERIFY_FIXTURE", "")
        if not exe or not os.path.exists(exe):
            self.skipTest("KR_VERIFY_FIXTURE not set")
        return Path(exe)

    def test_item319_channel_offsets_access_limits_and_copper(self):
        verifier = self._verifier()
        with tempfile.TemporaryDirectory() as td:
            dsn = Path(td) / "channel.dsn"
            ses = Path(td) / "channel.ses"
            _write_blocking_ses(ses)
            a, b = (4000, 10050), (12000, 10050)
            conn = {"id": "slot", "dsn_net": "SIG", "anchor_a": a, "anchor_b": b,
                    "pads_a": [("J1", "1", *a)], "pads_b": [("J2", "1", *b)]}

            def search(**kwargs):
                arms, = r2.shift_searches(verifier, dsn, [], [conn], (100, 0, 0), **kwargs)
                for arm in arms.values():
                    self.assertEqual(arm["ops"]["offgrid45_expansions"], 0)
                    self.assertEqual(arm["ops"]["free_angle_expansions"], 0)
                return r2.shift_comparison(arms)

            def wall(x0, x1, lo, hi):
                return [(x0, lo), (x1, lo), (x1, hi), (x0, hi)]

            def board(walls):
                _write_synthetic_dsn(dsn, pad_a=a, pad_b=b, keepout_polys=walls)

            # Radius 100 + clearance 150 + margin 10 leaves y = 10040..10060.
            board([wall(6000, 10000, 0, 9780), wall(6000, 10000, 10320, 20000)])
            narrow = search(session=None, threads=1)
            self.assertEqual(narrow, search(session=None, threads=4))
            self.assertEqual(narrow["candidate_shifts"], ["y", "xy"])
            self.assertEqual(r2.shift_summary([narrow])["candidates"], 1)
            for name, grid in narrow["grids"].items():
                self.assertTrue(grid["comparable"])
                self.assertGreater(grid["expansions"], 0)
                if name in ("y", "xy"):
                    self.assertEqual(grid["status"], "verified_grid")
                    points = [p for wire in grid["wires"] for p in wire[2:] if 6000 <= p[0] <= 10000]
                    self.assertTrue(points)
                    self.assertEqual({y for x, y in points}, {10050})
                else:
                    self.assertEqual(grid["status"], "exhausted")
                    self.assertFalse(grid["wires"])
            limited = search(session=None, threads=1, limit=1)
            self.assertEqual(limited["candidate_shifts"], [])
            for grid in limited["grids"].values():
                self.assertEqual((grid["status"], grid["expansions"]), ("work_limit", 1))
            # The shifted path can finish before the original search exhausts its queue.
            cap = narrow["grids"]["y"]["expansions"]
            partial = search(session=None, threads=1, limit=cap)
            self.assertEqual(partial["grids"]["original"]["status"], "work_limit")
            self.assertEqual(partial["grids"]["y"]["status"], "verified_grid")
            self.assertEqual(partial["candidate_shifts"], [])

            for walls, session, status in (
                ([wall(6000, 10000, 0, 20000)], None, "exhausted"),
                ([], None, "verified_grid"),
                ([], ses, "exhausted"),
            ):
                board(walls)
                result = search(session=session, threads=1)
                self.assertEqual(result["candidate_shifts"], [])
                self.assertEqual({g["status"] for g in result["grids"].values()}, {status})

            # A narrow channel through the pads gives access only on the two shifted rows.
            board([wall(0, 20000, 0, 9780), wall(0, 20000, 10320, 20000)])
            inaccessible = search(session=None, threads=1)
            self.assertEqual(inaccessible["grids"]["original"]["status"], "no_access")
            self.assertEqual(inaccessible["grids"]["y"]["status"], "verified_grid")
            self.assertFalse(inaccessible["grids"]["y"]["comparable"])
            self.assertEqual(inaccessible["candidate_shifts"], [])

    def test_item319_record_counts_only_the_proven_pair_once(self):
        sweeps = ROOT / "bench" / "sweeps"
        study = sweeps / "2026-12-26_item319-grid-shifts"
        screen = json.loads((study / "screen.json").read_text(encoding="utf-8"))
        proofs = json.loads((study / "proofs.json").read_text(encoding="utf-8"))
        ledger = json.loads((sweeps / "2026-12-25_item240-free-angle-open/results.json").read_text(encoding="utf-8"))
        reference = {b["board"]: b for b in ledger["boards"]}
        self.assertEqual(screen["missing_session_sha256"], {})
        self.assertEqual(len(screen["boards"]), 29)
        hashes = {}
        candidates = []
        bare_window_deltas = []
        anchor_resolutions = []
        for board in screen["boards"]:
            name = board["board"]
            self.assertNotIn(name, hashes)
            hashes[name] = board["session_sha256"]
            self.assertEqual(board["unmatched_edges"], [])
            self.assertEqual(len(board["connections"]), reference[name]["open"])
            for mode in ("bare", "routed"):
                rows = [c[mode] for c in board["connections"]]
                self.assertEqual(board["summary"][mode], r2.shift_summary(rows))
                for c, ref in zip(board["connections"], reference[name]["connections"]):
                    self.assertEqual(c["edge"], ref["edge"])
                    if mode == "routed":
                        self.assertEqual(c[mode]["window"], ref[mode]["window"])
                    elif c[mode]["window"] != ref[mode]["window"]:
                        self.assertEqual(c["bare_item240_window"], ref[mode]["window"])
                        bare_window_deltas.append((name, c["edge"]))
                    grids = c[mode]["grids"]
                    self.assertEqual(set(grids), set(r2.SHIFT_AXES))
                    self.assertEqual(grids["original"]["status"] == "verified_grid", ref[mode]["has_grid_path"])
                    for shift in c[mode]["candidate_shifts"]:
                        self.assertEqual(grids["original"]["status"], "exhausted")
                        self.assertTrue(all(grids["original"]["access"]) and all(grids[shift]["access"]))
                        self.assertEqual(grids[shift]["status"], "verified_grid")
                        self.assertTrue(grids[shift]["wires"])
                        candidates.append((name, c["edge"], mode, shift))
            for c in board["connections"]:
                if "anchor_resolution" in c:
                    anchor_resolutions.append((name, c["edge"]))
        self.assertEqual(hashes, ledger["session_sha256"])
        self.assertEqual(len(bare_window_deltas), 6)
        self.assertEqual(len(anchor_resolutions), 6)
        self.assertEqual(proofs["cli"], "10.0.9")
        self.assertEqual(proofs["verified_connections"], {"bare": 1, "routed": 16})
        proven_shifts = []
        for entry in proofs["proofs"]:
            self.assertTrue(entry["accepted"])
            for shift, result in entry["shifts"].items():
                self.assertTrue(result["accepted"])
                self.assertFalse(result["connected_before"])
                self.assertTrue(result["connected_after"])
                self.assertEqual(result["new_violations"], [])
                self.assertEqual(result["exact"], {"margin": [], "rule": [], "copper": []})
                proven_shifts.append((entry["board"], entry["edge"], entry["mode"], shift))
        self.assertEqual(sorted(candidates), sorted(proven_shifts))

    def test_item319_dsn_duplicate_suffixes_and_incident_anchor_matching(self):
        verifier = self._verifier()
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            dsn_path = td_path / "dup.dsn"
            dsn_path.write_text(
                """(pcb dup.dsn
  (parser
    (string_quote ")
    (space_in_quoted_tokens on)
    (host_cad "KiCad's Pcbnew")
    (host_version "10.0.9")
  )
  (resolution um 10)
  (unit um)
  (structure
    (layer F.Cu (type signal) (property (index 0)))
    (layer B.Cu (type signal) (property (index 1)))
    (boundary (path pcb 0 0 0 20000 0 20000 20000 0 20000 0 0))
    (via "Via[0-1]_600:300_um")
    (rule (width 200) (clearance 150) (clearance 150 (type default_smd)) (clearance 150 (type smd_smd)))
  )
  (placement
    (component "SW"
      (place J1 4000 10000 front 0)
    )
    (component "TP"
      (place TP4 12000 10000 front 0)
      (place TP4_1 14000 10000 front 0)
    )
  )
  (library
    (image "SW"
      (pin "Pad" 1 0 0)
      (pin "Pad" 1@1 0 2000)
    )
    (image "TP"
      (pin "Pad" 1 0 0)
    )
    (padstack "Pad"
      (shape (circle F.Cu 400))
      (attach off)
    )
    (padstack "Via[0-1]_600:300_um"
      (shape (circle F.Cu 600))
      (shape (circle B.Cu 600))
      (attach off)
    )
  )
  (network
    (net SIG (pins J1-1 J1-1@1 TP4-1 TP4_1-1))
    (class kicad_default "" SIG
      (circuit (use_via "Via[0-1]_600:300_um"))
      (rule (width 200) (clearance 150))
    )
  )
  (wiring)
)
""",
                encoding="utf-8",
            )
            # Both duplicate pin J1-1@1 and duplicate reference TP4_1-1 match within 2.0 um.
            conn_ok = [
                {
                    "id": "dup_ok",
                    "dsn_net": "SIG",
                    "anchor_a": (4000.0, 12000.0),
                    "anchor_b": (14000.0, 10000.0),
                    "pads_a": [("J1", "1", 4000.0, 10000.0), ("J1", "1", 4000.0, 12000.0)],
                    "pads_b": [("TP4", "1", 12000.0, 10000.0), ("TP4", "1", 14000.0, 10000.0)],
                }
            ]
            rows = r2.run_free_angle_fixture(
                verifier, dsn_path, [], conn_ok, grid_um=200.0, extra_args=["--grid-only", "1"]
            )
            self.assertEqual(rows[0]["note"], "verified_grid")

            # A pad shifted 50 um away must still fail in --grid-only 1 mode.
            conn_far = [
                {
                    "id": "dup_far",
                    "dsn_net": "SIG",
                    "anchor_a": (4000.0, 12050.0),
                    "anchor_b": (14000.0, 10000.0),
                    "pads_a": [("J1", "1", 4000.0, 12050.0)],
                    "pads_b": [("TP4", "1", 14000.0, 10000.0)],
                }
            ]
            with self.assertRaisesRegex(RuntimeError, "cannot match pad J1-1"):
                r2.run_free_angle_fixture(
                    verifier, dsn_path, [], conn_far, grid_um=200.0, extra_args=["--grid-only", "1"]
                )

            # Vertex-incident DRC representative resolution on routed copper.
            routed_pcb = {
                "tracks": [
                    {"net": "SIG", "kind": "segment", "layer": "In1.Cu",
                     "start_nm": [10_000_000, 5_000_000], "end_nm": [11_000_000, 5_000_000]},
                    {"net": "SIG", "kind": "segment", "layer": "In1.Cu",
                     "start_nm": [11_000_000, 5_000_000], "end_nm": [11_000_000, 7_000_000]},
                    {"net": "SIG", "kind": "segment", "layer": "In1.Cu",
                     "start_nm": [30_000_000, 5_000_000], "end_nm": [30_000_000, 7_000_000]},
                ],
                "vias": [
                    {"net": "SIG", "layers": ["F.Cu", "B.Cu"], "pos_nm": [11_000_000, 5_000_000]},
                ],
                "pads": [
                    {"net": "SIG", "ref": "J1", "number": "1", "pos_nm": [4_000_000, -10_000_000]},
                    {"net": "SIG", "ref": "J1", "number": "1", "pos_nm": [4_000_000, -12_000_000]},
                    {"net": "SIG", "ref": "TP4", "number": "1", "pos_nm": [12_000_000, -10_000_000]},
                ],
                "outers": [],
            }
            src_conn = {
                "edge": 1, "net": "SIG", "dsn_net": "SIG",
                "ends": "Pad 1 [SIG] of J1 on F.Cu <-> Track [SIG] on In1.Cu, length 1.0000 mm",
                "anchor_a": (4000.0, 10000.0), "anchor_b": (10000.0, -5000.0),
                "pads_a": [("J1", "1", 4000.0, 10000.0)], "pads_b": [("TP4", "1", 12000.0, 10000.0)],
                "cu_a": [], "cu_b": [],
            }
            ref_conn = {
                "edge": 1, "net": "SIG", "dsn_net": "SIG",
                "ends": "Pad 1 [SIG] of J1 on F.Cu <-> Track [SIG] on In1.Cu, length 2.0000 mm",
                "bare": {"id": "edge_1"},
            }
            matched, missing = r2.match_shift_edges([src_conn], [ref_conn], routed_pcb=routed_pcb)
            self.assertEqual(missing, [])
            self.assertEqual(matched[0][0]["anchor_b"], (11000.0, -5000.0))
            self.assertEqual(matched[0][0]["anchor_resolution"]["side"], "b")

            # Via-to-track incident resolution at the same shared vertex.
            via_conn = dict(src_conn, ends="Pad 1 [SIG] of J1 on F.Cu <-> Via [SIG] on F.Cu - B.Cu",
                            anchor_b=(11000.0, -5000.0))
            matched_v, missing_v = r2.match_shift_edges([via_conn], [ref_conn], routed_pcb=routed_pcb)
            self.assertEqual(missing_v, [])
            self.assertEqual(matched_v[0][0]["anchor_b"], (11000.0, -5000.0))

            # Non-incident segment far away must not match.
            far_ref = dict(ref_conn, ends="Pad 1 [SIG] of J1 on F.Cu <-> Track [SIG] on In1.Cu, length 9.0000 mm")
            _, missing_far = r2.match_shift_edges([src_conn], [far_ref], routed_pcb=routed_pcb)
            self.assertEqual(missing_far, [1])

            # Ambiguous incident segments (two 2.0000 mm segments meeting at the vertex) must not match.
            routed_amb = dict(routed_pcb, tracks=list(routed_pcb["tracks"]) + [
                {"net": "SIG", "kind": "segment", "layer": "In1.Cu",
                 "start_nm": [11_000_000, 5_000_000], "end_nm": [13_000_000, 5_000_000]},
            ])
            _, missing_amb = r2.match_shift_edges([src_conn], [ref_conn], routed_pcb=routed_amb)
            self.assertEqual(missing_amb, [1])

            # Cross-layer XY-only contact (In1.Cu vs B.Cu) without via or TH pad must not match.
            cross_tracks = [dict(t) for t in routed_pcb["tracks"]]
            cross_tracks[1]["layer"] = "B.Cu"
            cross_ref = dict(ref_conn, ends="Pad 1 [SIG] of J1 on F.Cu <-> Track [SIG] on B.Cu, length 2.0000 mm")
            routed_no_via = dict(routed_pcb, tracks=cross_tracks, vias=[])
            matched_nv, missing_nv = r2.match_shift_edges([src_conn], [cross_ref], routed_pcb=routed_no_via)
            self.assertEqual((len(matched_nv), missing_nv), (0, [1]))

            # Wrong-net via or blind via not reaching B.Cu must not connect In1.Cu to B.Cu.
            routed_bad_vias = dict(
                routed_no_via,
                copper_canonical=["F.Cu", "In1.Cu", "B.Cu"],
                vias=[
                    {"net": "OTHER", "layers": ["F.Cu", "B.Cu"], "pos_nm": [11_000_000, 5_000_000]},
                    {"net": "SIG", "layers": ["F.Cu", "In1.Cu"], "pos_nm": [11_000_000, 5_000_000]},
                ],
            )
            matched_bv, missing_bv = r2.match_shift_edges([src_conn], [cross_ref], routed_pcb=routed_bad_vias)
            self.assertEqual((len(matched_bv), missing_bv), (0, [1]))

            # Blind via without copper_canonical also fails to connect In1.Cu to B.Cu.
            routed_blind_bare = dict(
                routed_no_via,
                vias=[{"net": "SIG", "layers": ["F.Cu", "In1.Cu"], "pos_nm": [11_000_000, 5_000_000]}],
            )
            self.assertEqual(r2.match_shift_edges([src_conn], [cross_ref], routed_pcb=routed_blind_bare)[1], [1])

            # Same-net through via at the shared vertex connects In1.Cu and B.Cu.
            routed_with_via = dict(routed_no_via, vias=routed_pcb["vias"])
            matched_wv, missing_wv = r2.match_shift_edges([src_conn], [cross_ref], routed_pcb=routed_with_via)
            self.assertEqual((len(matched_wv), missing_wv), (1, []))
            routed_with_stack = dict(routed_with_via, copper_canonical=["F.Cu", "In1.Cu", "B.Cu"])
            self.assertEqual(r2.match_shift_edges([src_conn], [cross_ref], routed_pcb=routed_with_stack)[1], [])

            # Only plated thru_hole pads bridge layers; np_thru_hole, smd, connect, untyped, or wrong-net do not.
            import kicad_noswig as ns
            for pad_kind, expected_missing in (
                ("thru_hole", []),
                ("np_thru_hole", [1]),
                ("smd", [1]),
                ("connect", [1]),
            ):
                hole = "(drill 0.4)" if "thru" in pad_kind else ""
                pcb_txt = f"""(kicad_pcb (version 20260206) (generator "pcbnew")
  (general (thickness 1.6))
  (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" power) (2 "B.Cu" signal))
  (net "SIG")
  (footprint "J4" (layer "F.Cu") (at 11 5)
    (property "Reference" "J4" (at 0 0) (layer "F.SilkS"))
    (pad "1" {pad_kind} circle (at 0 0) (size 1 1) {hole} (layers "*.Cu") (net "SIG"))))"""
                parsed = ns.parse_board(pcb_txt)
                routed_pad_kind = dict(routed_no_via, pads=parsed["pads"])
                self.assertEqual(
                    r2.match_shift_edges([src_conn], [cross_ref], routed_pcb=routed_pad_kind)[1],
                    expected_missing,
                    pad_kind,
                )
            routed_bad_pads = dict(
                routed_no_via,
                pads=list(routed_no_via["pads"]) + [
                    {"net": "OTHER", "type": "thru_hole", "ref": "J2", "number": "1",
                     "pos_nm": [11_000_000, 5_000_000], "cu_layers": ["F.Cu", "In1.Cu", "B.Cu"]},
                    {"net": "SIG", "ref": "J3", "number": "1",
                     "pos_nm": [11_000_000, 5_000_000], "cu_layers": ["F.Cu", "In1.Cu", "B.Cu"]},
                    {"net": "SIG", "type": "thru_hole", "ref": "J5", "number": "1",
                     "pos_nm": [11_000_000, 5_000_000], "cu_layers": ["F.Cu"]},
                ],
            )
            self.assertEqual(r2.match_shift_edges([src_conn], [cross_ref], routed_pcb=routed_bad_pads)[1], [1])

            # Bare-window duplicate-pin verification checks ALL FOUR coordinates of BOTH windows.
            dup_conn = {
                "net": "SIG",
                "pads_a": [("J1", "1", 4000.0, 12000.0)],
                "pads_b": [("TP4", "1", 12000.0, 10000.0)],
            }
            self.assertTrue(r2._item240_duplicate_pin_bare_window_ok(
                routed_pcb, dup_conn, [0.0, 6000.0, 16000.0, 16000.0], [0.0, 6000.0, 16000.0, 14000.0]
            ))
            # Clamped outline case matches exact outer-bbox clamp + 1000 um.
            routed_clamped = dict(routed_pcb, outers=[[(1_000_000, -14_000_000), (14_000_000, -14_000_000),
                                                       (14_000_000, -7_000_000), (1_000_000, -7_000_000)]])
            self.assertTrue(r2._item240_duplicate_pin_bare_window_ok(
                routed_clamped, dup_conn, [0.0, 6000.0, 15000.0, 15000.0], [0.0, 6000.0, 15000.0, 14000.0]
            ))
            for bad_new in (
                [100.0, 6000.0, 16000.0, 16000.0],
                [0.0, 0.0, 1.0, 1.0],
                [],
                [0.0, 6000.0, 16000.0],
                [float("nan"), 6000.0, 16000.0, 16000.0],
                [float("inf"), 6000.0, 16000.0, 16000.0],
                [True, 6000.0, 16000.0, 16000.0],
                [16000.0, 6000.0, 0.0, 16000.0],
                [0.0, 6000.0, 16000.0, 14000.0],
            ):
                self.assertFalse(r2._item240_duplicate_pin_bare_window_ok(
                    routed_pcb, dup_conn, bad_new, [0.0, 6000.0, 16000.0, 14000.0]
                ))
            self.assertFalse(r2._item240_duplicate_pin_bare_window_ok(
                routed_pcb, dup_conn, [0.0, 6000.0, 16000.0, 16000.0], [10.0, 6000.0, 16000.0, 14000.0]
            ))
            # Non-collapsed pad pair returns False even if windows differ.
            non_dup_conn = {
                "net": "SIG",
                "pads_a": [("J1", "1", 4000.0, 10000.0)],
                "pads_b": [("TP4", "1", 12000.0, 10000.0)],
            }
            self.assertFalse(r2._item240_duplicate_pin_bare_window_ok(
                routed_pcb, non_dup_conn, [0.0, 6000.0, 16000.0, 16000.0], [0.0, 6000.0, 16000.0, 14000.0]
            ))

            # Shift window mismatch or invalid window in shift_comparison must raise ValueError.
            base_arm = {
                "window": [0.0, 6000.0, 16000.0, 16000.0],
                "note": "exhausted",
                "verified": False,
                "has_grid_path": False,
                "access": [1, 1],
                "ops": {"grid_expansions": 5},
                "wires": [],
                "via_sites": [],
            }
            bad_shift_arms = {k: dict(base_arm) for k in r2.SHIFT_AXES}
            bad_shift_arms["x"] = dict(base_arm, window=[100.0, 6000.0, 16000.0, 16000.0])
            with self.assertRaisesRegex(ValueError, "shift window mismatch"):
                r2.shift_comparison(bad_shift_arms)
            invalid_win_arms = {k: dict(base_arm, window=[]) for k in r2.SHIFT_AXES}
            with self.assertRaisesRegex(ValueError, "invalid shift window"):
                r2.shift_comparison(invalid_win_arms)

    def test_item240_fixture_grid_offgrid45_free_angle_only_and_no_path(self):
        verifier = self._verifier()
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)

            # 1. Grid path fixture (open board)
            dsn_grid = td_path / "grid.dsn"
            _write_synthetic_dsn(dsn_grid, pad_a=(4000, 10000), pad_b=(12000, 10000), keepout_polys=[])
            conn_open = [
                {
                    "id": "c_grid",
                    "dsn_net": "SIG",
                    "anchor_a": (4000.0, 10000.0),
                    "anchor_b": (12000.0, 10000.0),
                    "pads_a": [("J1", "1", 4000.0, 10000.0)],
                    "pads_b": [("J2", "1", 12000.0, 10000.0)],
                }
            ]
            res_grid = r2.run_free_angle_fixture(verifier, dsn_grid, [], conn_open, grid_um=200.0)
            res_grid_2 = r2.run_free_angle_fixture(verifier, dsn_grid, [], conn_open, grid_um=200.0)
            self.assertEqual(res_grid[0]["path_class"], "grid_path")
            self.assertTrue(res_grid[0]["verified"])
            self.assertGreater(res_grid[0]["ops"]["total_operations"], 0)
            # Deterministic output and exact counted operations across runs
            self.assertEqual(res_grid, res_grid_2)

            # 1b. Routed foreign copper blocks the same bare-board grid path
            ses_blk = td_path / "blk.ses"
            _write_blocking_ses(ses_blk, x_um=8000.0)
            res_routed_blk = r2.run_free_angle_fixture(
                verifier, dsn_grid, [], conn_open, grid_um=200.0, ses_path=ses_blk, include_routed=True
            )
            self.assertEqual(res_routed_blk[0]["path_class"], "no_path")
            self.assertFalse(res_routed_blk[0]["verified"])
            self.assertGreater(res_routed_blk[0]["ops"]["exact_predicates"], 0)

            # 2. No path fixture (solid wall)
            dsn_no = td_path / "no_path.dsn"
            _write_synthetic_dsn(
                dsn_no,
                pad_a=(4000, 10000),
                pad_b=(12000, 10000),
                keepout_polys=[[(7500, 0), (8500, 0), (8500, 20000), (7500, 20000)]],
            )
            res_no = r2.run_free_angle_fixture(verifier, dsn_no, [], conn_open, grid_um=200.0)
            self.assertEqual(res_no[0]["path_class"], "no_path")
            self.assertFalse(res_no[0]["verified"])
            self.assertGreater(res_no[0]["ops"]["grid_expansions"], 0)

            # 3. Off-grid 45-degree only fixture (20 um horizontal corridor centered at y=9900 on 200 um grid)
            dsn_o45 = td_path / "offgrid45.dsn"
            _write_synthetic_dsn(
                dsn_o45,
                pad_a=(4000, 9900),
                pad_b=(12000, 9900),
                keepout_polys=[
                    [(6000, 0), (10000, 0), (10000, 9630), (6000, 9630)],
                    [(6000, 10170), (10000, 10170), (10000, 20000), (6000, 20000)],
                ],
            )
            conn_o45 = [
                {
                    "id": "c_o45",
                    "dsn_net": "SIG",
                    "anchor_a": (4000.0, 9900.0),
                    "anchor_b": (12000.0, 9900.0),
                    "pads_a": [("J1", "1", 4000.0, 9900.0)],
                    "pads_b": [("J2", "1", 12000.0, 9900.0)],
                }
            ]
            res_o45 = r2.run_free_angle_fixture(verifier, dsn_o45, [], conn_o45, grid_um=200.0)
            self.assertEqual(res_o45[0]["path_class"], "off_grid_45_only")
            self.assertTrue(res_o45[0]["verified"])
            self.assertFalse(res_o45[0]["has_non_45_segment"])

            # 4. Free-angle only fixture (narrow 26.57-degree slanted corridor where grid and 45-deg fail)
            import math
            inv_s5 = 1.0 / math.sqrt(5.0)
            nx, ny = -inv_s5, 2.0 * inv_s5
            half_gap = 285.0
            u0 = (6000.0 + nx * half_gap, 9000.0 + ny * half_gap)
            u1 = (10000.0 + nx * half_gap, 11000.0 + ny * half_gap)
            l0 = (6000.0 - nx * half_gap, 9000.0 - ny * half_gap)
            l1 = (10000.0 - nx * half_gap, 11000.0 - ny * half_gap)
            dsn_fa = td_path / "free_angle.dsn"
            _write_synthetic_dsn(
                dsn_fa,
                pad_a=(4800, 8400),
                pad_b=(11200, 11600),
                keepout_polys=[
                    [u0, u1, (u1[0], 19500.0), (u0[0], 19500.0)],
                    [(l0[0], 500.0), (l1[0], 500.0), l1, l0],
                ],
            )
            conn_fa = [
                {
                    "id": "c_fa",
                    "dsn_net": "SIG",
                    "anchor_a": (4800.0, 8400.0),
                    "anchor_b": (11200.0, 11600.0),
                    "pads_a": [("J1", "1", 4800.0, 8400.0)],
                    "pads_b": [("J2", "1", 11200.0, 11600.0)],
                }
            ]
            res_fa = r2.run_free_angle_fixture(verifier, dsn_fa, [], conn_fa, grid_um=200.0)
            self.assertEqual(res_fa[0]["path_class"], "free_angle_only")
            self.assertTrue(res_fa[0]["verified"])
            self.assertTrue(res_fa[0]["has_non_45_segment"])
            self.assertGreater(res_fa[0]["ops"]["free_angle_expansions"], 0)
            self.assertEqual(r2.run_free_angle_fixture(verifier, dsn_fa, [], [], grid_um=200.0), [])

    def test_item240_summary_kill_criterion_and_markdown(self):
        def mk_conn(edge: int, bare_cls: str, routed_cls: str):
            return {
                "board": "syn_board",
                "edge": edge,
                "net": "SIG",
                "dsn_net": "SIG",
                "ends": "J1-1 <-> J2-1",
                "bare": {
                    "path_class": bare_cls,
                    "verified": bare_cls != "no_path",
                    "ops": {"grid_expansions": 10, "offgrid45_expansions": 5, "free_angle_expansions": 3,
                            "clearance_checks": 20, "via_checks": 2, "exact_predicates": 4,
                            "verify_calls": 1, "waypoints_built": 12, "total_operations": 45},
                },
                "routed": {
                    "path_class": routed_cls,
                    "verified": routed_cls != "no_path",
                    "ops": {"grid_expansions": 12, "offgrid45_expansions": 6, "free_angle_expansions": 4,
                            "clearance_checks": 25, "via_checks": 3, "exact_predicates": 9,
                            "verify_calls": 1, "waypoints_built": 14, "total_operations": 60},
                },
            }

        boards = [
            {"board": "b_zero", "grid_um": 100.0, "open": 0, "connections": []},
            {
                "board": "b_mixed",
                "grid_um": 100.0,
                "open": 4,
                "connections": [
                    mk_conn(1, "grid_path", "grid_path"),
                    mk_conn(2, "grid_path", "off_grid_45_only"),
                    mk_conn(3, "free_angle_only", "free_angle_only"),
                    mk_conn(4, "no_path", "no_path"),
                ],
            },
        ]
        summary = r2.summarize_free_angle_ledger(boards, kill_threshold=20)
        self.assertEqual(summary["open_connections"], 4)
        self.assertEqual(summary["routed"]["grid_path"], 1)
        self.assertEqual(summary["routed"]["off_grid_45_only"], 1)
        self.assertEqual(summary["routed"]["free_angle_only"], 1)
        self.assertEqual(summary["routed"]["no_path"], 1)
        self.assertTrue(summary["kill_criterion"]["close_items_241_and_245"])
        self.assertEqual(summary["kill_criterion"]["verdict"], "KILL_241_245")

        keep = r2.summarize_free_angle_ledger(boards, kill_threshold=1)
        self.assertFalse(keep["kill_criterion"]["close_items_241_and_245"])
        self.assertEqual(keep["kill_criterion"]["verdict"], "KEEP_241_245")

        md = r2.format_free_angle_markdown(summary)
        self.assertIn("`b_mixed`", md)
        self.assertIn("**All (2 boards)**", md)

        # CLI requires --verifier when --free-angle-runs is set
        self.assertEqual(r2.main(["--free-angle-runs", "nonexistent"]), 2)

    def test_item240_run_directory_cli_with_zero_and_open_board(self):
        verifier = self._verifier()
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            run_dir = td_path / "runs"
            run_dir.mkdir()
            # Minimal zero-open board
            (run_dir / "clean_board.routed.drc.json").write_text(
                json.dumps({"unconnected_items": []}), encoding="utf-8"
            )
            (run_dir / "clean_board.route.json").write_text(
                json.dumps({"grid_um": 100.0}), encoding="utf-8"
            )
            # Minimal 1-open board with synthetic routed PCB, DSN, SES
            _write_synthetic_dsn(
                run_dir / "open_board.dsn", pad_a=(4000, 10000), pad_b=(12000, 10000), keepout_polys=[]
            )
            _write_blocking_ses(run_dir / "open_board.ses", x_um=8000.0)
            (run_dir / "open_board.route.json").write_text(json.dumps({"grid_um": 200.0}), encoding="utf-8")
            pcb_text = """(kicad_pcb (version 20241229) (generator "pcbnew")
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
  )
  (net 0 "")
  (net 1 "SIG")
  (net 2 "OBS")
  (footprint "Test:Pad" (layer "F.Cu") (at 4 -10)
    (property "Reference" "J1")
    (pad "1" smd circle (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "SIG") (uuid "pad-a-uuid"))
  )
  (footprint "Test:Pad" (layer "F.Cu") (at 12 -10)
    (property "Reference" "J2")
    (pad "1" smd circle (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "SIG") (uuid "pad-b-uuid"))
  )
  (segment (start 4 -10) (end 4.4 -10) (width 0.2) (layer "F.Cu") (net 1) (uuid "seg-a-uuid"))
  (via (at 4.4 -10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid "via-a-uuid"))
  (segment (start 12 -10) (end 11.6 -10) (width 0.2) (layer "F.Cu") (net 1) (uuid "seg-b-uuid"))
)
"""
            (run_dir / "open_board.routed.kicad_pcb").write_text(pcb_text, encoding="utf-8")
            drc = {
                "unconnected_items": [
                    {
                        "items": [
                            {"uuid": "pad-a-uuid", "description": "Pad 1 [SIG] of J1 on F.Cu", "pos": {"x": 4.0, "y": -10.0}},
                            {"uuid": "pad-b-uuid", "description": "Pad 1 [SIG] of J2 on F.Cu", "pos": {"x": 12.0, "y": -10.0}},
                        ]
                    }
                ]
            }
            (run_dir / "open_board.routed.drc.json").write_text(json.dumps(drc), encoding="utf-8")

            out_json = td_path / "item240.json"
            out_md = td_path / "item240.md"
            rc = r2.main(
                [
                    "--free-angle-runs",
                    str(run_dir),
                    "--verifier",
                    str(verifier),
                    "--out-json",
                    str(out_json),
                    "--out-md",
                    str(out_md),
                ]
            )
            self.assertEqual(rc, 0)
            payload = json.loads(out_json.read_text(encoding="utf-8"))
            self.assertEqual(payload["summary"]["boards_count"], 2)
            self.assertEqual(payload["summary"]["open_connections"], 1)
            self.assertEqual(payload["summary"]["bare"]["grid_path"], 1)
            self.assertEqual(payload["summary"]["routed"]["no_path"], 1)
            self.assertIn("open_board", out_md.read_text(encoding="utf-8"))

            # Item 319 compares both modes with the exact windows from this replay.
            ref = next(b for b in payload["boards"] if b["board"] == "open_board")
            drc["kicad_version"] = "10.0.9"
            drc["unconnected_items"][0]["items"].reverse()
            (run_dir / "open_board.routed.drc.json").write_text(json.dumps(drc), encoding="utf-8")
            meta = {"grid_um": 200.0, "expansions": 7}
            (run_dir / "open_board.route.json").write_text(json.dumps(meta), encoding="utf-8")
            sha = hashlib.sha256((run_dir / "open_board.ses").read_bytes()).hexdigest()
            board = r2.shift_board(run_dir, ref, sha, 7, verifier, 4)
            self.assertEqual(board["unmatched_edges"], [])
            self.assertEqual(board["summary"]["bare"]["x"]["status"], {"verified_grid": 1})
            self.assertEqual(board["summary"]["routed"]["xy"]["status"], {"exhausted": 1})
            with self.assertRaisesRegex(ValueError, "session or expansion"):
                r2.shift_board(run_dir, ref, sha, 8, verifier, 1)
            with self.assertRaisesRegex(ValueError, "session or expansion"):
                r2.shift_board(run_dir, ref, "wrong", 7, verifier, 1)
            ref["connections"][0]["bare"]["window"][0] += 1
            with self.assertRaisesRegex(ValueError, "window differs"):
                r2.shift_board(run_dir, ref, sha, 7, verifier, 1)
            ref["connections"][0]["ends"] = "other pins"
            self.assertEqual(r2.shift_board(run_dir, ref, sha, 7, verifier, 1)["unmatched_edges"], [1])
            drc["kicad_version"] = "10.0.8"
            (run_dir / "open_board.routed.drc.json").write_text(json.dumps(drc), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "KiCad 10.0.9"):
                r2.shift_board(run_dir, ref, sha, 7, verifier, 1)
            with self.assertRaisesRegex(ValueError, "unknown board"):
                r2.shift_ledger([run_dir], verifier, 1)


if __name__ == "__main__":
    unittest.main()
