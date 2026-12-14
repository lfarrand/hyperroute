#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/conflict_graph_replay.py (Step R1)."""
from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import conflict_graph_replay as cgr  # noqa: E402


def _make_meta(
    nets_spec: list[tuple[int, str, float, float, float, float, int]] | None = None,
    grid_um: float = 100.0,
    w_def_um: float = 100.0,
    c_def_um: float = 100.0,
    hole_clearance_um: float = 200.0,
    hole_to_hole_um: float = 250.0,
) -> cgr.BoardMeta:
    if nets_spec is None:
        nets_spec = [
            (0, "N0", 200.0, 100.0, 600.0, 300.0, 2),
            (1, "N1", 200.0, 100.0, 600.0, 300.0, 2),
            (2, "N2", 200.0, 100.0, 600.0, 300.0, 3),
            (3, "FROZEN", 200.0, 100.0, 600.0, 300.0, 2),
        ]
    nets = {
        nid: cgr.NetMeta(
            net_id=nid,
            name=name,
            w=w,
            c=c,
            via_dia=vd,
            via_drill=vdr,
            pads=pads,
            hpwl=1000.0,
        )
        for nid, name, w, c, vd, vdr, pads in nets_spec
    }
    return cgr.BoardMeta(
        grid_um=grid_um,
        w_def_um=w_def_um,
        c_def_um=c_def_um,
        nx=200,
        ny=200,
        nl=2,
        hole_clearance_um=hole_clearance_um,
        hole_to_hole_um=hole_to_hole_um,
        routed_margin_um=1.0,
        k_zero_gap_um=1e-6,
        nets=nets,
    )


def _cand(
    net_id: int,
    segs: list[list[int]],
    vias: list[list[int]] | None = None,
    routed: int = 1,
    connections: int = 1,
    first_pass: int = 1,
    cand_id: int = 0,
) -> cgr.RouteCandidate:
    return cgr.make_candidate(
        net_id=net_id,
        cand_id=cand_id,
        first_pass=first_pass,
        routed=routed,
        connections=connections,
        raw_conns=[{"segs": segs, "vias": vias or []}],
    )


class GeometryAndClearanceTests(unittest.TestCase):
    def test_point_and_segment_distances(self) -> None:
        self.assertEqual(cgr.dist_point_segment_sq(5, 5, 5, 5, 5, 5), 0.0)
        self.assertEqual(cgr.dist_point_segment_sq(8, 9, 5, 5, 5, 5), 25.0)
        self.assertEqual(cgr.dist_point_segment_sq(0, 3, 2, 0, 6, 0), 13.0)
        self.assertEqual(cgr.dist_point_segment_sq(8, 3, 2, 0, 6, 0), 13.0)
        self.assertEqual(cgr.dist_point_segment_sq(4, 3, 2, 0, 6, 0), 9.0)

        # Crossing, T-junction, collinear overlap, and disjoint segments
        self.assertTrue(cgr.segments_intersect(0, 0, 10, 10, 0, 10, 10, 0))
        self.assertTrue(cgr.segments_intersect(0, 0, 10, 0, 5, 0, 5, 5))
        self.assertTrue(cgr.segments_intersect(0, 0, 10, 0, 5, 0, 15, 0))
        self.assertTrue(cgr.segments_intersect(5, 0, 15, 0, 0, 0, 10, 0))
        self.assertTrue(cgr.segments_intersect(0, 0, 5, 0, 5, 0, 10, 0))
        self.assertFalse(cgr.segments_intersect(0, 0, 4, 0, 6, 0, 10, 0))
        self.assertFalse(cgr.segments_intersect(0, 0, 10, 0, 0, 2, 10, 2))
        self.assertEqual(cgr.dist_segment_segment_sq(0, 0, 10, 10, 0, 10, 10, 0), 0.0)
        self.assertEqual(cgr.dist_segment_segment_sq(0, 0, 10, 0, 0, 3, 10, 3), 9.0)

    def test_track_track_clearance_layers_narrow_and_cache(self) -> None:
        meta = _make_meta()
        # Net 0 and Net 1: w=200, c=100 -> required centre distance > 300 um (3 grid cells at 100 um)
        a = _cand(0, [[0, 0, 0, 10, 0, 0]])
        b_hit = _cand(1, [[0, 0, 3, 10, 3, 0]])  # 300 um <= 300 + eps -> conflict
        b_ok = _cand(1, [[0, 0, 4, 10, 4, 0]])   # 400 um > 300 -> clean
        b_other_layer = _cand(1, [[1, 0, 0, 10, 0, 0]])  # layer 1 -> clean
        b_far = _cand(1, [[0, 50, 50, 60, 50, 0]])

        counter = cgr.WorkCounter()
        cache: dict[tuple[tuple[int, str], tuple[int, str]], bool] = {}

        # Same net / empty checks
        self.assertFalse(cgr.candidates_conflict(a, a, meta, counter=counter, cache=cache))
        empty = _cand(1, [], [])
        self.assertFalse(cgr.candidates_conflict(a, empty, meta, counter=counter, cache=cache))

        self.assertTrue(cgr.candidates_conflict(a, b_hit, meta, counter=counter, cache=cache))
        self.assertFalse(cgr.candidates_conflict(a, b_ok, meta, counter=counter, cache=cache))
        self.assertFalse(cgr.candidates_conflict(a, b_other_layer, meta, counter=counter, cache=cache))
        self.assertFalse(cgr.candidates_conflict(a, b_far, meta, counter=counter, cache=cache))
        self.assertGreaterEqual(counter.bbox_rejects, 1)

        # Second call hits cache regardless of argument order
        hits_before = counter.cache_hits
        self.assertTrue(cgr.candidates_conflict(b_hit, a, meta, counter=counter, cache=cache))
        self.assertEqual(counter.cache_hits, hits_before + 1)

        # Narrow segment (w_def_um=100 -> hw=50): 50 + 50 + 100 = 200 um (2 cells)
        a_nar = _cand(0, [[0, 0, 0, 10, 0, 1]])
        b_nar_ok = _cand(1, [[0, 0, 3, 10, 3, 1]])  # 300 um > 200 um -> clean
        b_nar_hit = _cand(1, [[0, 0, 2, 10, 2, 1]])  # 200 um <= 200 um -> conflict
        self.assertFalse(cgr.candidates_conflict(a_nar, b_nar_ok, meta))
        self.assertTrue(cgr.candidates_conflict(a_nar, b_nar_hit, meta))

    def test_via_via_and_via_track_rules_including_drill(self) -> None:
        # Via dia=400 (r=200), drill=300 (r=150), c=100, hole_clearance=300, hole_to_hole=400
        # Via-via copper threshold: 200+200+100 = 500 um
        # Via-via hole-to-hole threshold: 150+150+400 = 700 um (governs!)
        # Via-track copper threshold: 200+100+100 = 400 um
        # Via-track hole clearance threshold: 150+100+300 = 550 um (governs!)
        meta = _make_meta(
            nets_spec=[
                (0, "N0", 200.0, 100.0, 400.0, 300.0, 2),
                (1, "N1", 200.0, 100.0, 400.0, 300.0, 2),
            ],
            grid_um=100.0,
            hole_clearance_um=300.0,
            hole_to_hole_um=400.0,
        )
        va = _cand(0, [[0, 0, 0, 0, 0, 0]], vias=[[0, 0]])
        vb_hit = _cand(1, [[1, 7, 0, 7, 0, 0]], vias=[[7, 0]])  # 700 um <= 700 -> drill-to-drill hit
        vb_ok = _cand(1, [[1, 8, 0, 8, 0, 0]], vias=[[8, 0]])   # 800 um > 700 -> clean
        self.assertTrue(cgr.candidates_conflict(va, vb_hit, meta))
        self.assertFalse(cgr.candidates_conflict(va, vb_ok, meta))

        # Via(0) at (0,0) vs Track(1) on layer 1 at y=5 (500 um <= 550 hole clearance) vs y=6 (600 um)
        tb_hit = _cand(1, [[1, 0, 5, 10, 5, 0]], vias=[])
        tb_ok = _cand(1, [[1, 0, 6, 10, 6, 0]], vias=[])
        self.assertTrue(cgr.candidates_conflict(va, tb_hit, meta))
        self.assertFalse(cgr.candidates_conflict(va, tb_ok, meta))
        # Symmetric call (Track A vs Via B)
        self.assertTrue(cgr.candidates_conflict(tb_hit, va, meta))

        # Asymmetric drill: via A has drill=300, via B has drill=0 -> hole_clearance applies to A's drill vs B's land
        meta_asym = _make_meta(
            nets_spec=[
                (0, "N0", 200.0, 100.0, 400.0, 300.0, 2),
                (1, "N1", 200.0, 100.0, 400.0, 0.0, 2),
            ],
            grid_um=100.0,
            hole_clearance_um=300.0,
            hole_to_hole_um=400.0,
        )
        # drill_a/2 + via_b/2 + hc = 150 + 200 + 300 = 650 um (6 cells = 600 hit, 7 cells = 700 ok)
        vb_6 = _cand(1, [[1, 6, 0, 6, 0, 0]], vias=[[6, 0]])
        vb_7 = _cand(1, [[1, 7, 0, 7, 0, 0]], vias=[[7, 0]])
        self.assertTrue(cgr.candidates_conflict(va, vb_6, meta_asym))
        self.assertTrue(cgr.candidates_conflict(vb_6, va, meta_asym))
        self.assertFalse(cgr.candidates_conflict(va, vb_7, meta_asym))

    def test_spatial_bucket_path_matches_exact_clearance(self) -> None:
        meta = _make_meta()
        # >16 segments per net triggers the 64-cell spatial bucket index for both seg-seg and via-seg
        segs_a = [[0, i * 10, 0, i * 10 + 5, 0, 0] for i in range(25)]
        segs_b_ok = [[0, i * 10, 10, i * 10 + 5, 10, 0] for i in range(25)]
        segs_b_hit = [[0, i * 10, 10, i * 10 + 5, 10, 0] for i in range(24)] + [[0, 240, 2, 245, 2, 0]]
        ca = _cand(0, segs_a, vias=[[0, 50]])
        cb_ok = _cand(1, segs_b_ok, vias=[[200, 100]])
        cb_hit = _cand(1, segs_b_hit, vias=[[200, 100]])
        cb_via_hit = _cand(1, segs_b_ok, vias=[[10, 2]])  # via near segs_a at y=0
        self.assertTrue(bool(ca.all_seg_buckets))
        self.assertFalse(cgr.candidates_conflict(ca, cb_ok, meta))
        self.assertTrue(cgr.candidates_conflict(ca, cb_hit, meta))
        self.assertTrue(cgr.candidates_conflict(cb_hit, ca, meta))
        self.assertTrue(cgr.candidates_conflict(ca, cb_via_hit, meta))


class ConflictGraphSolverTests(unittest.TestCase):
    def test_earlier_paths_resolve_three_net_conflict_with_frozen_copper(self) -> None:
        meta = _make_meta()
        # Frozen net 3 occupies y=20 (blocks anything near y=20)
        frozen = {3: _cand(3, [[0, 0, 20, 20, 20, 0]], routed=1, connections=1)}

        # Net 0: cand 0 (pass 1) at y=0 (clean), cand 1 (pass 2) at y=10 (clashes at pass 2)
        # Net 1: cand 0 (pass 1) at y=20 (hits frozen!), cand 1 (pass 2) at y=10 (clashes with net 0/2)
        #        cand 2 (pass 3) at y=5 (clean against y=0, y=10, y=20!)
        # Net 2: cand 0 (pass 1) at y=10 (clean if N0=y0, N1=y5!), cand 1 (pass 2) at y=10
        pools = {
            0: [
                _cand(0, [[0, 0, 0, 20, 0, 0]], routed=1, connections=1, first_pass=1, cand_id=0),
                _cand(0, [[0, 0, 10, 20, 10, 0]], routed=1, connections=1, first_pass=2, cand_id=1),
            ],
            1: [
                _cand(1, [[0, 0, 20, 20, 20, 0]], routed=1, connections=1, first_pass=1, cand_id=0),
                _cand(1, [[0, 0, 10, 20, 10, 0]], routed=1, connections=1, first_pass=2, cand_id=1),
                _cand(1, [[0, 0, 5, 20, 5, 0]], routed=1, connections=1, first_pass=3, cand_id=2),
            ],
            2: [
                _cand(2, [[0, 0, 10, 20, 10, 0]], routed=2, connections=2, first_pass=1, cand_id=0),
            ],
        }

        f_counter = cgr.WorkCounter()
        feasible = cgr.filter_candidates_against_frozen([0, 1, 2], pools, frozen, meta, f_counter)
        # Net 1's cand 0 at y=20 must be filtered out by frozen net 3!
        self.assertEqual(len(feasible[1]), 2)
        self.assertEqual([c.cand_id for c in feasible[1]], [1, 2])

        i_counter = cgr.WorkCounter()
        sol = cgr.solve_conflict_graph([0, 1, 2], feasible, meta, i_counter, frozen_routes=frozen)
        self.assertTrue(sol.all_nets_assigned)
        self.assertTrue(sol.all_nets_full_routed)
        self.assertTrue(sol.verified_clean)
        self.assertEqual(sol.total_routed, 4)
        self.assertEqual(sol.selected[0].cand_id, 0)
        self.assertEqual(sol.selected[1].cand_id, 2)
        self.assertEqual(sol.selected[2].cand_id, 0)

    def test_unsatisfiable_cluster_picks_highest_weight_and_tiebreaks(self) -> None:
        meta = _make_meta()
        # Net 0 (routed=1) and Net 2 (routed=2) occupy the exact same track at y=0 -> mutually exclusive.
        # Net 2 also has two candidates with routed=2: one with 1 via, one with 0 vias -> solver picks 0 vias.
        feasible = {
            0: [_cand(0, [[0, 0, 0, 10, 0, 0]], routed=1, connections=1, first_pass=1, cand_id=0)],
            2: [
                _cand(2, [[0, 0, 0, 10, 0, 0]], vias=[[5, 0]], routed=2, connections=2, first_pass=1, cand_id=0),
                _cand(2, [[0, 0, 0, 10, 0, 0]], vias=[], routed=2, connections=2, first_pass=2, cand_id=1),
            ],
        }
        sol = cgr.solve_conflict_graph([0, 2], feasible, meta, cgr.WorkCounter())
        self.assertFalse(sol.all_nets_assigned)
        self.assertTrue(sol.verified_clean)
        self.assertEqual(sol.total_routed, 2)
        self.assertIsNone(sol.selected[0])
        self.assertIsNotNone(sol.selected[2])
        self.assertEqual(sol.selected[2].cand_id, 1)
        self.assertEqual(sol.total_vias, 0)

    def test_budget_limit_and_verify_selection_negative(self) -> None:
        meta = _make_meta()
        c0 = _cand(0, [[0, 0, 0, 10, 0, 0]], routed=1, connections=1, cand_id=0)
        c1 = _cand(1, [[0, 0, 0, 10, 0, 0]], routed=1, connections=1, cand_id=0)
        frozen = {3: _cand(3, [[0, 0, 0, 10, 0, 0]], routed=1, connections=1, cand_id=0)}
        self.assertFalse(cgr.verify_selection({0: c0, 1: c1}, {}, meta))
        self.assertFalse(cgr.verify_selection({0: c0}, frozen, meta))

        # Tiny node budget hits cleanly without crashing
        sol = cgr.solve_conflict_graph([0, 1], {0: [c0], 1: [c1]}, meta, cgr.WorkCounter(), max_solver_nodes=1)
        self.assertTrue(sol.budget_hit)
        self.assertTrue(sol.verified_clean)

    def test_outcome_class_distinguishes_frozen_blocked_vs_path_shortage(self) -> None:
        meta = _make_meta()
        # Frozen net 3 sits at y=20.
        # Case A (frozen_blocked): N0 pass1@y=20 (hits frozen), pass2@y=0; N1 pass1@y=0.
        # Unfrozen: N0(y=20) + N1(y=0) is compatible! Frozen: N0(y=20) is removed, so N0 & N1 clash!
        p1 = cgr.PassRecord(
            pass_num=1, pass_expansions=100, pass_searches=3, conflict_vertices=2,
            routed_nets=(0, 1, 3), conflict_nets=(0, 3),
            net_work={0: (40, 1), 1: (40, 1), 3: (20, 1)},
            net_states={
                0: _cand(0, [[0, 0, 20, 10, 20, 0]], first_pass=1),
                1: _cand(1, [[0, 0, 0, 10, 0, 0]], first_pass=1),
                3: _cand(3, [[0, 0, 20, 10, 20, 0]], first_pass=1),
            },
        )
        p2 = cgr.PassRecord(
            pass_num=2, pass_expansions=100, pass_searches=2, conflict_vertices=2,
            routed_nets=(0,), conflict_nets=(0, 1),
            net_work={0: (100, 2)},
            net_states={0: _cand(0, [[0, 0, 0, 10, 0, 0]], first_pass=2)},
        )
        tr_fb = cgr.ReplayTrace(
            meta=meta, passes=(p1, p2),
            final=cgr.FinalRecord(2, 200, 5, {0: (1, 1), 1: (1, 1), 3: (1, 1)}),
        )
        act, pools, rec = cgr.build_state_at_pass(tr_fb, 2)
        ev_fb = cgr.evaluate_cluster_at_checkpoint(tr_fb, 2, [0, 1], "fb", act, pools, rec)
        self.assertEqual(ev_fb["outcome_class"], "frozen_blocked")
        self.assertFalse(ev_fb["r1_frozen_result"]["all_nets_assigned"])
        self.assertTrue(ev_fb["r1_unfrozen_upper_bound"]["all_nets_assigned"])

        # Case B (path_generation_shortage): N0 and N1 only ever produced y=0 -> incompatible even unfrozen!
        p1_ps = cgr.PassRecord(
            pass_num=1, pass_expansions=100, pass_searches=2, conflict_vertices=2,
            routed_nets=(0, 1), conflict_nets=(0, 1),
            net_work={0: (50, 1), 1: (50, 1)},
            net_states={
                0: _cand(0, [[0, 0, 0, 10, 0, 0]], first_pass=1),
                1: _cand(1, [[0, 0, 0, 10, 0, 0]], first_pass=1),
            },
        )
        tr_ps = cgr.ReplayTrace(
            meta=meta, passes=(p1_ps,),
            final=cgr.FinalRecord(1, 100, 2, {0: (1, 1), 1: (0, 1)}),
        )
        act2, pools2, rec2 = cgr.build_state_at_pass(tr_ps, 1)
        ev_ps = cgr.evaluate_cluster_at_checkpoint(tr_ps, 1, [0, 1], "ps", act2, pools2, rec2)
        self.assertEqual(ev_ps["outcome_class"], "path_generation_shortage")
        self.assertFalse(ev_ps["r1_unfrozen_upper_bound"]["all_nets_assigned"])

        # Case C (budget_hit)
        ev_bh = cgr.evaluate_cluster_at_checkpoint(
            tr_ps, 1, [0, 1], "bh", act2, pools2, rec2, max_solver_nodes=1
        )
        self.assertEqual(ev_bh["outcome_class"], "budget_hit")

        # Board relaxation controls: monotonic extension adds dropped net using its earlier path
        p1_ext = cgr.PassRecord(
            pass_num=1, pass_expansions=100, pass_searches=2, conflict_vertices=0,
            routed_nets=(0, 1), conflict_nets=(),
            net_work={0: (50, 1), 1: (50, 1)},
            net_states={
                0: _cand(0, [[0, 0, 10, 10, 10, 0]], routed=2, connections=2, first_pass=1),
                1: _cand(1, [[0, 0, 0, 10, 0, 0]], routed=1, connections=1, first_pass=1),
            },
        )
        p2_ext = cgr.PassRecord(
            pass_num=2, pass_expansions=100, pass_searches=1, conflict_vertices=2,
            routed_nets=(1,), conflict_nets=(0, 1),
            net_work={1: (100, 1)},
            net_states={1: _cand(1, [[0, 0, 10, 10, 10, 0]], routed=1, connections=1, first_pass=2)},
        )
        tr_ext = cgr.ReplayTrace(
            meta=meta, passes=(p1_ext, p2_ext),
            final=cgr.FinalRecord(2, 200, 3, {0: (2, 2), 1: (1, 1)}),
        )
        act_e, pools_e, _ = cgr.build_state_at_pass(tr_ext, 2)
        adj_e, _ = cgr.build_active_conflict_graph(act_e, meta)
        bc_e = cgr.compute_board_relaxation_controls(tr_ext, act_e, pools_e, adj_e)
        self.assertEqual(bc_e["pass_t_greedy_nets"], 1)
        self.assertEqual(bc_e["mono_ext_added_nets"], 1)
        self.assertEqual(bc_e["mono_ext_added_connections"], 1)
        self.assertEqual(bc_e["mono_ext_total_board_clean_connections"], 3)
        self.assertTrue(bc_e["mono_ext_verified_clean"])


class EndToEndTraceAndCliTests(unittest.TestCase):
    def _write_synthetic_trace(self, path: str, include_final: bool = True) -> None:
        meta = {
            "type": "meta",
            "grid_um": 100.0,
            "w_def_um": 100.0,
            "c_def_um": 100.0,
            "nx": 200,
            "ny": 200,
            "nl": 2,
            "hole_clearance_um": 200.0,
            "hole_to_hole_um": 250.0,
            "routed_margin_um": 1.0,
            "k_zero_gap_um": 1e-6,
            "nets": [
                {"id": 0, "name": "A", "w": 200.0, "c": 100.0, "via_dia": 500.0, "via_drill": 250.0, "pads": 2, "hpwl": 1000.0},
                {"id": 1, "name": "B", "w": 200.0, "c": 100.0, "via_dia": 500.0, "via_drill": 250.0, "pads": 2, "hpwl": 1000.0},
                {"id": 2, "name": "C", "w": 200.0, "c": 100.0, "via_dia": 500.0, "via_drill": 250.0, "pads": 2, "hpwl": 1000.0},
                {"id": 3, "name": "BG", "w": 200.0, "c": 100.0, "via_dia": 500.0, "via_drill": 250.0, "pads": 2, "hpwl": 500.0},
            ],
        }
        # Pass 1: A@y=0, B@y=0 (clash with A), C@y=10 (clean), BG@y=50 (far clean)
        p1 = {
            "type": "pass",
            "pass": 1,
            "pass_expansions": 4000,
            "pass_searches": 4,
            "conflict_vertices": 10,
            "routed_nets": [0, 1, 2, 3],
            "conflict_nets": [0, 1],
            "net_work": {"0": [1000, 1], "1": [1000, 1], "2": [1000, 1], "3": [1000, 1]},
            "net_states": [
                {"net": 0, "routed": 1, "connections": 1, "conns": [{"segs": [[0, 10, 0, 0, 0, 0]], "vias": []}]},
                {"net": 1, "routed": 1, "connections": 1, "conns": [{"segs": [[0, 0, 0, 10, 0, 0]], "vias": []}]},
                {"net": 2, "routed": 1, "connections": 1, "conns": [{"segs": [[0, 0, 10, 10, 10, 0]], "vias": []}]},
                {"net": 3, "routed": 1, "connections": 1, "conns": [{"segs": [[0, 0, 50, 10, 50, 0]], "vias": []}]},
            ],
        }
        # Pass 2: A moves to y=10 (clashes with C!), B moves to y=20 (clean!), C stays y=10.
        # Note: A(pass 1 @ y=0) + B(pass 2 @ y=20) + C(pass 1 @ y=10) are ALL mutually compatible!
        p2 = {
            "type": "pass",
            "pass": 2,
            "pass_expansions": 3000,
            "pass_searches": 2,
            "conflict_vertices": 8,
            "routed_nets": [0, 1],
            "conflict_nets": [0, 2],
            "net_work": {"0": [1500, 1], "1": [1500, 1]},
            "net_states": [
                {"net": 0, "routed": 1, "connections": 1, "conns": [{"segs": [[0, 0, 10, 10, 10, 0]], "vias": []}]},
                {"net": 1, "routed": 1, "connections": 1, "conns": [{"segs": [[0, 0, 20, 10, 20, 0]], "vias": []}]},
            ],
        }
        # Pass 3: A and C reroute cleanly (representing future work R1 could avoid at pass 2!)
        p3 = {
            "type": "pass",
            "pass": 3,
            "pass_expansions": 5000,
            "pass_searches": 3,
            "conflict_vertices": 0,
            "routed_nets": [0, 2],
            "conflict_nets": [],
            "net_work": {"0": [2500, 1], "2": [2500, 2]},
            "net_states": [
                {"net": 0, "routed": 1, "connections": 1, "conns": [{"segs": [[0, 0, 0, 10, 0, 0]], "vias": []}]},
                {"net": 2, "routed": 1, "connections": 1, "conns": [{"segs": [[0, 0, 10, 10, 10, 0]], "vias": []}]},
            ],
        }
        fin = {
            "type": "final",
            "iterations": 3,
            "total_expansions": 12000,
            "total_searches": 9,
            "final_nets": [[0, 1, 1], [1, 1, 1], [2, 1, 1], [3, 1, 1]],
        }
        records = [meta, p1, p2, p3]
        if include_final:
            records.append(fin)
        with open(path, "w", encoding="utf-8") as fh:
            for rec in records:
                fh.write(json.dumps(rec) + "\n")

    def test_end_to_end_replay_and_cli(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            trace_path = os.path.join(tmp, "trace.jsonl")
            json_out = os.path.join(tmp, "out.json")
            md_out = os.path.join(tmp, "out.md")
            self._write_synthetic_trace(trace_path, include_final=True)

            rc = cgr.main([
                "--trace", trace_path,
                "--board", "synth_demo",
                "--checkpoints", "2,3",
                "--cluster-sizes", "2,4",
                "--json", json_out,
                "--md", md_out,
            ])
            self.assertEqual(rc, 0)
            with open(json_out, encoding="utf-8") as fh:
                data = json.load(fh)
            self.assertEqual(data["board"], "synth_demo")
            self.assertEqual(data["trace_summary"]["negotiation_passes"], 3)

            cp2 = data["checkpoints"][0]
            self.assertEqual(cp2["checkpoint_pass"], 2)
            self.assertEqual(cp2["parity"]["only_hyperroute"], 0)
            self.assertEqual(cp2["parity"]["only_exact_pairwise"], 0)
            # At pass 2, A(0) and C(2) conflict; A's pass-1 route at y=0 resolves the conflict!
            nat = cp2["natural_aggregate"]
            self.assertEqual(nat["components_tested"], 1)
            self.assertEqual(nat["components_fully_resolved"], 1)
            self.assertEqual(nat["connections_restored_vs_pass_t_clean"], 1)
            self.assertEqual(nat["strict_avoided_expansions"], 5000)
            self.assertEqual(nat["strict_avoided_searches"], 3)
            self.assertEqual(nat["strict_avoided_share_of_board_tail_pct"], 100.0)
            bc = cp2["board_controls"]
            self.assertEqual(bc["active_conflict_edges"], 1)
            self.assertEqual(bc["edges_compat_vs_clean_frozen"], 1)
            self.assertEqual(bc["pass_t_greedy_nets"], 1)
            self.assertTrue(bc["mono_ext_verified_clean"])
            self.assertTrue(os.path.exists(md_out))
            with open(md_out, encoding="utf-8") as fh:
                md_text = fh.read()
            self.assertIn("synth_demo", md_text)

            # Pass 3 also deduplicates A's return to its pass-1 route
            trace = cgr.load_trace(trace_path)
            _, pools3, _ = cgr.build_state_at_pass(trace, 3)
            self.assertEqual(len(pools3[0]), 2)
            self.assertEqual(pools3[0][0].passes, (1, 3))

    def test_trace_loading_edge_and_error_cases(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            # Missing final record still loads cleanly
            no_fin = os.path.join(tmp, "nofin.jsonl")
            self._write_synthetic_trace(no_fin, include_final=False)
            tr = cgr.load_trace(no_fin)
            self.assertEqual(tr.final.iterations, 3)
            self.assertEqual(tr.final.total_expansions, 12000)
            with self.assertRaises(ValueError):
                cgr.build_state_at_pass(tr, 0)
            with self.assertRaises(ValueError):
                cgr.build_state_at_pass(tr, 4)

            # Missing meta
            bad1 = os.path.join(tmp, "bad1.jsonl")
            with open(bad1, "w", encoding="utf-8") as fh:
                fh.write("\n")
            with self.assertRaises(ValueError):
                cgr.load_trace(bad1)

            # Unknown record type
            bad2 = os.path.join(tmp, "bad2.jsonl")
            with open(bad2, "w", encoding="utf-8") as fh:
                fh.write(json.dumps({"type": "bogus"}) + "\n")
            with self.assertRaises(ValueError):
                cgr.load_trace(bad2)

            # Meta only, no passes
            bad3 = os.path.join(tmp, "bad3.jsonl")
            with open(bad3, "w", encoding="utf-8") as fh:
                fh.write(
                    json.dumps({
                        "type": "meta", "grid_um": 100, "w_def_um": 100, "c_def_um": 100,
                        "nx": 10, "ny": 10, "nl": 2, "hole_clearance_um": 0,
                        "hole_to_hole_um": 0, "routed_margin_um": 1, "nets": [],
                    }) + "\n"
                )
            with self.assertRaises(ValueError):
                cgr.load_trace(bad3)

    def test_extract_local_cluster_empty_and_bounded(self) -> None:
        adj = {0: {1, 2}, 1: {0, 2, 3}, 2: {0, 1}, 3: {1, 4}, 4: {3}}
        rec = {0: 5, 1: 8, 2: 7, 3: 2, 4: 1}
        self.assertEqual(cgr.extract_local_cluster(adj, 99, 4, rec), [])
        self.assertEqual(cgr.extract_local_cluster(adj, 0, 3, rec), [0, 1, 2])
        self.assertEqual(cgr.extract_local_cluster(adj, 0, 10, rec), [0, 1, 2, 3, 4])


if __name__ == "__main__":
    unittest.main()
