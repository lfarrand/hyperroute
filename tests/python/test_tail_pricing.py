# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/tail_pricing.py (Step S11; pure Python, no KiCad required)."""
import io
import json
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import tail_pricing as tp  # noqa: E402


def _make_report(
    board,
    pass_specs,
    *,
    connections=100,
    routed=95,
    post_exp=1_000_000,
    include_profile_nets=True,
    omit_conflict_nets=False,
    coarse_exp=0,
):
    """Build a synthetic hyperroute --report dict from [(nets, exp, conf_nets, conf_verts), ...]."""
    phases = [{"phase": "setup", "seconds": 0.0}, {"phase": "static build", "seconds": 0.01}]
    neg_total = 0
    for idx, spec in enumerate(pass_specs, 1):
        nets_routed, exp, conf_nets, conf_verts = spec
        neg_total += exp
        ph = {
            "phase": f"negotiate {idx}",
            "seconds": 0.1,
            "expansions": exp,
            "coarse_expansions": coarse_exp,
            "searches": max(1, nets_routed * 2),
            "batched_nets": nets_routed,
        }
        if not omit_conflict_nets:
            ph["conflict_nets"] = conf_nets
        if include_profile_nets:
            if nets_routed > 0:
                top_e = exp // 2
                rest = exp - top_e
                ph["net_columns"] = [
                    "order",
                    "net",
                    "batch",
                    "x0",
                    "y0",
                    "x1",
                    "y1",
                    "expansions",
                    "solo_expansions",
                ]
                ph["nets"] = [[0, 1, 0, 0, 0, 10, 10, top_e, 0]]
                if nets_routed > 1:
                    ph["nets"].append([1, 2, 0, 0, 0, 10, 10, rest, 0])
            if conf_nets > 0:
                ph["conflict_columns"] = ["net", "name", "vertices", "x0", "y0", "x1", "y1", "cells_hash"]
                base_v = conf_verts // conf_nets
                rem_v = conf_verts - base_v * conf_nets
                ph["conflicts"] = [
                    [k, f"N{k}", base_v + (rem_v if k == 0 else 0), 0, 0, 5, 5, str(100 + k)]
                    for k in range(conf_nets)
                ]
        phases.append(ph)

    phases.append({"phase": "endgame", "seconds": 0.05, "expansions": post_exp, "searches": 10})
    phases.append({"phase": "cleanup", "seconds": 0.02, "expansions": 0, "searches": 0})
    return {
        "input": f"/tmp/{board}.dsn",
        "output": f"/tmp/{board}.ses",
        "connections": connections,
        "connections_routed": routed,
        "connections_off_board": 0,
        "expansions": neg_total + post_exp,
        "iterations": len(pass_specs),
        "phases": phases,
    }


def _make_bench_row(
    board,
    pass_specs,
    *,
    connections=100,
    routed_kicad=95,
    routed_router=None,
    post_exp=1_000_000,
    vias=20,
    new_violations=None,
    pass_cap=None,
):
    rep = _make_report(
        board,
        pass_specs,
        connections=connections,
        routed=routed_kicad if routed_router is None else routed_router,
        post_exp=post_exp,
    )
    row = {
        "board": board,
        "score": {"routed": routed_kicad, "connections": connections, "off_board": 0},
        "copper": {"vias": vias, "track_mm": 123.4},
        "new_violations": list(new_violations or []),
        "router": rep,
    }
    if pass_cap is not None:
        row["pass_cap"] = pass_cap
    return row


class PassTraceParsing(unittest.TestCase):
    def test_extracts_profile_nets_and_bench_row(self):
        specs = [
            (40, 10_000_000, 30, 600),
            (30, 12_000_000, 15, 210),
            (15, 8_000_000, 0, 0),
        ]
        row = _make_bench_row("demo_a", specs, connections=100, routed_kicad=100, post_exp=500_000, vias=12)
        tr = tp.extract_pass_trace(row)
        self.assertEqual(tr["board"], "demo_a")
        self.assertEqual(tr["total_passes"], 3)
        self.assertEqual(tr["neg_expansions"], 30_000_000)
        self.assertEqual(tr["post_neg_expansions"], 500_000)
        self.assertEqual(tr["total_expansions"], 30_500_000)
        self.assertEqual(tr["routed_kicad"], 100)
        self.assertEqual(tr["vias"], 12)
        self.assertEqual(tr["new_violations"], 0)
        self.assertAlmostEqual(tr["pass1_exp_per_net"], 250_000.0)
        self.assertEqual(tr["passes"][0]["conflict_vertices"], 600)
        self.assertAlmostEqual(tr["passes"][0]["top_net_share"], 0.5)
        self.assertEqual([p["best_conflict_nets"] for p in tr["passes"]], [30, 15, 0])
        self.assertEqual([p["delta_best_conflicts"] for p in tr["passes"]], [0, 15, 15])
        self.assertEqual([p["since_best"] for p in tr["passes"]], [0, 0, 0])

    def test_fallbacks_when_conflict_nets_omitted(self):
        # With --profile-nets conflicts list present, conflict_nets falls back to len(conflicts).
        rep_with_c = _make_report(
            "fallback_c",
            [(10, 1000, 5, 50), (5, 800, 2, 10)],
            include_profile_nets=True,
            omit_conflict_nets=True,
        )
        tr_c = tp.extract_pass_trace(rep_with_c)
        self.assertEqual([p["conflict_nets"] for p in tr_c["passes"]], [5, 2])

        # Without conflict_nets or conflicts list, falls back to next pass batched_nets, last is None.
        rep_bare = _make_report(
            "fallback_bare",
            [(10, 1000, 5, 50), (5, 800, 2, 10)],
            include_profile_nets=False,
            omit_conflict_nets=True,
        )
        tr_b = tp.extract_pass_trace(rep_bare)
        self.assertEqual([p["conflict_nets"] for p in tr_b["passes"]], [5, None])
        self.assertIsNone(tr_b["passes"][0]["conflict_vertices"])
        self.assertIsNone(tr_b["passes"][0]["top_net_share"])

    def test_empty_and_unknown_board_report(self):
        tr = tp.extract_pass_trace({"phases": [], "expansions": 0})
        self.assertEqual(tr["board"], "unknown")
        self.assertEqual(tr["total_passes"], 0)
        self.assertEqual(tr["pass1_exp_per_net"], 0.0)


class YieldCurveComputation(unittest.TestCase):
    def test_curve_and_checkpoint_intervals(self):
        specs = [
            (100, 20_000_000, 80, 1000),
            (80, 20_000_000, 50, 500),
            (50, 20_000_000, 48, 480),
            (48, 20_000_000, 47, 470),
            (47, 20_000_000, 47, 470),
        ]
        base_row = _make_bench_row("video", specs, connections=200, routed_kicad=190, post_exp=10_000_000, vias=80)
        tr = tp.extract_pass_trace(base_row)
        cp2 = tp.extract_checkpoint_summary(
            _make_bench_row("video", specs[:2], connections=200, routed_kicad=185, post_exp=10_000_000, vias=74),
            pass_cap=2,
        )
        cp5 = tp.extract_checkpoint_summary(base_row, pass_cap=5)
        curve = tp.build_yield_curve(tr, {2: cp2, 5: cp5}, window=2)

        # Passes 1..2 have no 2-pass trailing window yet (need idx >= window).
        self.assertIsNone(curve["passes"][0]["window_expansions"])
        self.assertIsNone(curve["passes"][1]["window_expansions"])
        # Pass 3 compares against pass 1: exp=40M, best 80 -> 48 (cleared 32).
        p3 = curve["passes"][2]
        self.assertEqual(p3["window_expansions"], 40_000_000)
        self.assertEqual(p3["window_cleared"], 32)
        self.assertAlmostEqual(p3["window_exp_per_cleared"], 40_000_000 / 32)
        # Pass 5 compares against pass 3: exp=40M, best 48 -> 47 (cleared 1).
        p5 = curve["passes"][4]
        self.assertEqual(p5["window_cleared"], 1)
        self.assertEqual(p5["window_effective_exp_per_cleared"], 40_000_000.0)
        # Checkpoint attached at pass 2 and pass 5.
        self.assertEqual(curve["passes"][1]["checkpoint"]["routed_kicad"], 185)
        self.assertEqual(len(curve["checkpoint_intervals"]), 1)
        iv = curve["checkpoint_intervals"][0]
        self.assertEqual(iv["from_pass"], 2)
        self.assertEqual(iv["to_pass"], 5)
        self.assertEqual(iv["delta_routed_kicad"], 5)
        self.assertEqual(iv["delta_total_expansions"], 60_000_000)
        self.assertAlmostEqual(iv["total_exp_per_connection"], 12_000_000.0)
        self.assertEqual(iv["delta_vias"], 6)

    def test_invalid_window_rejected(self):
        tr = tp.extract_pass_trace(_make_report("b", [(5, 100, 0, 0)]))
        with self.assertRaises(ValueError):
            tp.build_yield_curve(tr, window=0)


class StopRuleSimulation(unittest.TestCase):
    def test_empty_and_single_pass_traces(self):
        rule = tp.StopRule(name="r", kind="window_exp_per_cleared", window=3, max_exp_per_cleared=10_000_000, min_pass=4)
        empty = tp.extract_pass_trace(_make_report("empty", []))
        sim_e = tp.simulate_stop_rule(empty, rule)
        self.assertEqual(sim_e["reason"], "empty")
        self.assertFalse(sim_e["triggered"])

        single_conv = tp.extract_pass_trace(_make_report("one_conv", [(10, 5000, 0, 0)]))
        sim_sc = tp.simulate_stop_rule(single_conv, rule)
        self.assertEqual(sim_sc["reason"], "converged")
        self.assertEqual(sim_sc["stop_pass"], 1)
        self.assertFalse(sim_sc["triggered"])

        single_open = tp.extract_pass_trace(_make_report("one_open", [(10, 5000, 3, 20)]))
        sim_so = tp.simulate_stop_rule(single_open, rule)
        self.assertEqual(sim_so["reason"], "baseline_end")
        self.assertFalse(sim_so["triggered"])

    def test_converging_board_never_triggers_early(self):
        specs = [
            (50, 2_000_000, 30, 300),
            (30, 1_500_000, 12, 100),
            (12, 800_000, 4, 30),
            (4, 300_000, 0, 0),
        ]
        tr = tp.extract_pass_trace(_make_report("fast", specs))
        rule = tp.StopRule(
            name="r_20M",
            kind="window_exp_per_cleared",
            window=3,
            max_exp_per_cleared=20_000_000,
            min_pass=2,
            min_window_exp=20_000_000,
        )
        sim = tp.simulate_stop_rule(tr, rule)
        self.assertEqual(sim["reason"], "converged")
        self.assertEqual(sim["stop_pass"], 4)
        self.assertFalse(sim["triggered"])

    def test_plateau_triggers_at_exact_integer_threshold(self):
        # Passes 1..8: fast drop 100->50 by pass 4, then slow 1-net drops costing 20M/pass.
        specs = [
            (120, 20_000_000, 100, 2000),
            (100, 20_000_000, 80, 1500),
            (80, 20_000_000, 60, 1000),
            (60, 20_000_000, 50, 800),
            (50, 20_000_000, 49, 780),
            (49, 20_000_000, 48, 760),
            (48, 20_000_000, 47, 740),
            (47, 20_000_000, 46, 720),
        ]
        tr = tp.extract_pass_trace(_make_report("plateau", specs))
        # Over W=3 at pass 7 (vs pass 4): w_exp = 60M, w_cleared = 50 - 47 = 3 -> 20M/cleared.
        # Strict inequality `w_exp > M * max(1, w_cleared)` means M=20M must NOT fire at pass 7!
        exact_rule = tp.StopRule(
            name="exact_20M",
            kind="window_exp_per_cleared",
            window=3,
            max_exp_per_cleared=20_000_000,
            min_pass=5,
            min_window_exp=20_000_000,
        )
        self.assertFalse(tp.simulate_stop_rule(tr, exact_rule)["triggered"])

        # At M=19_999_999 it fires at pass 7 (saving pass 8's 20M).
        tight_rule = tp.StopRule(
            name="tight",
            kind="window_exp_per_cleared",
            window=3,
            max_exp_per_cleared=19_999_999,
            min_pass=5,
            min_window_exp=19_999_999,
        )
        sim = tp.simulate_stop_rule(tr, tight_rule)
        self.assertTrue(sim["triggered"])
        self.assertEqual(sim["reason"], "marginal_yield")
        self.assertEqual(sim["stop_pass"], 7)
        self.assertEqual(sim["window_exp_at_stop"], 60_000_000)
        self.assertEqual(sim["window_cleared_at_stop"], 3)
        self.assertEqual(sim["neg_expansions_saved"], 20_000_000)

    def test_other_rule_kinds_and_baseline_stall(self):
        # Pass 1: 100 nets, 10M -> 100k exp/net. Passes 2..8: tiny drops or stall.
        specs = [
            (100, 10_000_000, 50, 500),
            (50, 10_000_000, 40, 400),
            (40, 10_000_000, 39, 390),
            (39, 10_000_000, 39, 390),
            (39, 10_000_000, 38, 380),
            (38, 10_000_000, 38, 380),
            (38, 10_000_000, 38, 380),
            (38, 10_000_000, 38, 380),
        ]
        tr = tp.extract_pass_trace(_make_report("board_x", specs))

        # window_pass1_mult: e1 = 100k; at pass 5 (vs pass 2), w_exp=30M, w_cleared=2 -> 15M/clr = 150 * e1.
        norm_rule = tp.StopRule(
            name="norm_100",
            kind="window_pass1_mult",
            window=3,
            pass1_mult=100,
            min_pass=4,
            min_window_exp=10_000_000,
        )
        sim_n = tp.simulate_stop_rule(tr, norm_rule)
        self.assertTrue(sim_n["triggered"])
        self.assertEqual(sim_n["reason"], "marginal_yield_norm")
        self.assertEqual(sim_n["stop_pass"], 5)

        # stall_min_drop with min_drop=3 and stall_iterations=3 fires at pass 5 (passes 3,4,5 all fail drop>=3).
        drop_rule = tp.StopRule(
            name="drop3",
            kind="stall_min_drop",
            window=3,
            min_drop=3,
            min_pass=4,
            min_window_exp=10_000_000,
            stall_iterations=3,
        )
        sim_d = tp.simulate_stop_rule(tr, drop_rule)
        self.assertTrue(sim_d["triggered"])
        self.assertEqual(sim_d["reason"], "stall_min_drop")
        self.assertEqual(sim_d["stop_pass"], 5)

        # max_passes reference rule.
        cap_rule = tp.StopRule(name="cap4", kind="max_passes", max_passes=4)
        sim_c = tp.simulate_stop_rule(tr, cap_rule)
        self.assertTrue(sim_c["triggered"])
        self.assertEqual(sim_c["reason"], "max_passes")
        self.assertEqual(sim_c["stop_pass"], 4)

        # Baseline stall_iterations=3 triggers at pass 8 (passes 6, 7, 8 equal 38).
        stall_rule = tp.StopRule(
            name="stall3",
            kind="window_exp_per_cleared",
            window=3,
            max_exp_per_cleared=10_000_000_000,
            min_pass=2,
            stall_iterations=3,
        )
        sim_st = tp.simulate_stop_rule(tr, stall_rule)
        self.assertEqual(sim_st["reason"], "baseline_stall")
        self.assertEqual(sim_st["stop_pass"], 8)

        # Unknown rule kind raises ValueError.
        bad_rule = tp.StopRule(name="bad", kind="bogus")
        with self.assertRaises(ValueError):
            tp.simulate_stop_rule(tr, bad_rule)

    def test_coarse_expansions_excluded_and_zero_limit_disables_rule(self):
        # Each pass has 10M fine expansions plus 4M coarse expansions (14M phase total).
        # Pass 10 clears 0 conflicts from pass 6's best (12 -> 12): fine window is 40M, total is 56M.
        counts = [20, 19, 18, 17, 16, 12, 14, 13, 14, 15, 10, 0]
        specs = [(50, 14_000_000, c, c * 10) for c in counts]
        rep = _make_report("fine_only", specs, coarse_exp=4_000_000)
        tr = tp.extract_pass_trace(rep)
        self.assertEqual(tr["neg_expansions"], 12 * 14_000_000)
        self.assertEqual(tr["fine_neg_expansions"], 12 * 10_000_000)

        curve = tp.build_yield_curve(tr, window=4)
        p10 = curve["passes"][9]
        self.assertEqual(p10["window_expansions"], 40_000_000)
        self.assertEqual(p10["window_cleared"], 0)
        self.assertEqual(p10["window_effective_exp_per_cleared"], 40_000_000.0)

        # At M=40M, total expansions (56M) exceed 40M, but fine expansions (40M) equal M: must NOT stop.
        rule_40m = tp.StopRule(
            name="seq_40M",
            kind="window_exp_per_cleared",
            window=4,
            min_pass=10,
            max_exp_per_cleared=40_000_000,
        )
        sim_eq = tp.simulate_stop_rule(tr, rule_40m)
        self.assertEqual((sim_eq["stop_pass"], sim_eq["reason"]), (12, "converged"))

        # Add one fine expansion on pass 10 (40,000,001 > 40M): must stop at pass 10.
        rep["phases"][2 + 9]["expansions"] += 1
        tr_plus1 = tp.extract_pass_trace(rep)
        sim_hit = tp.simulate_stop_rule(tr_plus1, rule_40m)
        self.assertEqual((sim_hit["stop_pass"], sim_hit["reason"]), (10, "marginal_yield"))
        self.assertEqual(sim_hit["window_exp_at_stop"], 40_000_001)
        self.assertEqual(sim_hit["fine_neg_expansions_saved"], 20_000_000)
        self.assertEqual(sim_hit["neg_expansions_saved"], 28_000_000)

        # M <= 0 disables window_exp_per_cleared, matching src/router_negotiate.cpp.
        for disabled_limit in (0, -1):
            rule_off = tp.StopRule(
                name="seq_off",
                kind="window_exp_per_cleared",
                window=4,
                min_pass=10,
                max_exp_per_cleared=disabled_limit,
            )
            sim_off = tp.simulate_stop_rule(tr_plus1, rule_off)
            self.assertEqual((sim_off["stop_pass"], sim_off["reason"]), (12, "converged"))

        # Invalid coarse_expansions (negative or greater than phase expansions) raises ValueError.
        for bad_coarse in (-1, 15_000_000):
            bad_rep = _make_report("bad_coarse", [(10, 14_000_000, 5, 50)], coarse_exp=bad_coarse)
            with self.assertRaises(ValueError):
                tp.extract_pass_trace(bad_rep)


class MenuAndCli(unittest.TestCase):
    def _build_fixture(self):
        small_specs = [(20, 400_000, 5, 20), (5, 200_000, 0, 0)]
        vid_specs = [
            (200, 20_000_000, 150, 2000),
            (150, 25_000_000, 100, 1000),
            (100, 25_000_000, 99, 990),
            (99, 25_000_000, 98, 980),
            (98, 25_000_000, 97, 970),
            (97, 25_000_000, 96, 960),
        ]
        cf_specs = [
            (100, 5_000_000, 40, 400),
            (40, 4_000_000, 10, 100),
            (10, 2_000_000, 0, 0),
        ]
        baseline_rows = [
            _make_bench_row("small", small_specs, connections=50, routed_kicad=50, post_exp=100_000, vias=2),
            _make_bench_row("kit-dev-coldfire-xilinx_5213", cf_specs, connections=534, routed_kicad=530, post_exp=10_000_000, vias=287),
            _make_bench_row("video", vid_specs, connections=1458, routed_kicad=1424, post_exp=200_000_000, vias=935),
        ]
        cp_rows = [
            _make_bench_row(
                "video",
                vid_specs[:4],
                connections=1458,
                routed_kicad=1420,
                post_exp=180_000_000,
                vias=910,
                pass_cap=4,
            ),
            _make_bench_row(
                "video",
                vid_specs[:5],
                connections=1458,
                routed_kicad=1422,
                post_exp=190_000_000,
                vias=925,
                pass_cap=5,
            ),
        ]
        return baseline_rows, cp_rows

    def test_evaluate_menu_and_drc_clean_flags(self):
        base_rows, cp_rows = self._build_fixture()
        traces = {r["board"]: tp.extract_pass_trace(r) for r in base_rows}
        cps = {
            "video": {
                4: tp.extract_checkpoint_summary(cp_rows[0], pass_cap=4),
                5: tp.extract_checkpoint_summary(cp_rows[1], pass_cap=5),
                6: tp.extract_checkpoint_summary(base_rows[2], pass_cap=6),
            }
        }
        r_yield = tp.StopRule(
            name="yield_w2_m20M",
            kind="window_exp_per_cleared",
            window=2,
            max_exp_per_cleared=20_000_000,
            min_pass=4,
            min_window_exp=20_000_000,
        )
        r_cap4 = tp.StopRule(name="cap_4", kind="max_passes", max_passes=4)
        r_unverified = tp.StopRule(name="cap_3", kind="max_passes", max_passes=3)
        r_base = tp.StopRule(name="base", kind="max_passes", max_passes=40)

        evals = [tp.evaluate_rule(traces, cps, r) for r in (r_yield, r_cap4, r_unverified, r_base)]
        # r_yield and r_cap4 both stop video at pass 4 and leave small & coldfire untouched.
        self.assertEqual(evals[0]["boards_triggered"], ["video"])
        self.assertEqual(set(evals[0]["untouched_boards"]), {"small", "kit-dev-coldfire-xilinx_5213"})
        self.assertTrue(evals[0]["all_verified"])
        self.assertTrue(evals[0]["all_drc_clean"])
        self.assertEqual(evals[0]["totals"]["connections_traded"], 4)
        self.assertEqual(evals[0]["totals"]["expansions_saved"], 70_000_000)

        # r_unverified triggers at pass 3, which has no KiCad checkpoint.
        self.assertFalse(evals[2]["all_verified"])
        self.assertIsNone(evals[2]["totals"])

        # select_decision32_menu collapses r_yield and r_cap4, preferring window_exp_per_cleared.
        menu = tp.select_decision32_menu(evals)
        self.assertEqual(len(menu), 2)
        self.assertEqual(menu[0]["rule"]["name"], "yield_w2_m20M")
        self.assertEqual(menu[0]["equivalent_rules"], ["yield_w2_m20M", "cap_4"])
        self.assertEqual(menu[1]["rule"]["name"], "base")

        # Markdown formatting includes rule name, video counts, and untouched count.
        md = tp.format_menu_markdown(menu)
        self.assertIn("`yield_w2_m20M`", md)
        self.assertIn("1420/1458 (-4)", md)
        self.assertIn("2/3", md)

        # A DRC violation on a triggered checkpoint marks all_drc_clean = False.
        dirty_cp = dict(cps["video"][4], new_violations=2)
        dirty_ev = tp.evaluate_rule(traces, {"video": {4: dirty_cp}}, r_yield)
        self.assertFalse(dirty_ev["all_drc_clean"])
        self.assertEqual(dirty_ev["totals"]["new_violations"], 2)

        # A partial checkpoint missing vias/new_violations is treated as unverified rather than crashing.
        partial_cp = dict(cps["video"][4], vias=None)
        partial_ev = tp.evaluate_rule(traces, {"video": {4: partial_cp}}, r_yield)
        self.assertFalse(partial_ev["all_verified"])
        self.assertIsNone(partial_ev["totals"])

        # Gaining connections (conn_traded < 0) or spending more expansions (exp_saved < 0) formats cleanly.
        gain_cp = dict(cps["video"][4], routed_kicad=1428, total_expansions=360_000_000)
        gain_ev = tp.evaluate_rule(traces, {"video": {4: gain_cp}}, r_yield)
        self.assertEqual(gain_ev["totals"]["connections_traded"], -4)
        self.assertIsNone(gain_ev["totals"]["exp_per_traded_connection"])
        gain_md = tp.format_menu_markdown([gain_ev])
        self.assertIn("1428/1458 (+4)", gain_md)
        self.assertIn("(+15.00M)", gain_md)
        self.assertNotIn("(--", gain_md)

        # Summary-dict checkpoint loading and non-dict/unrelated entries in _load_checkpoints.
        with tempfile.TemporaryDirectory() as td:
            sum_p = os.path.join(td, "summaries.json")
            with open(sum_p, "w", encoding="utf-8") as f:
                json.dump({"checkpoints": [cps["video"][4], "ignore", {"foo": "bar"}]}, f)
            loaded = tp._load_checkpoints([sum_p])
            self.assertEqual(loaded["video"][4]["routed_kicad"], 1420)

        # Yield curve with missing conflict_nets keeps window_cleared as None.
        bare = tp.extract_pass_trace(
            _make_report(
                "bare",
                [(10, 1000, 5, 10), (5, 900, 3, 6)],
                include_profile_nets=False,
                omit_conflict_nets=True,
            )
        )
        bare_curve = tp.build_yield_curve(bare, window=1)
        self.assertIsNone(bare_curve["passes"][1]["window_cleared"])
        self.assertIn("### bare", tp.format_curve_markdown(bare_curve))

    def test_cli_end_to_end_json_and_md(self):
        base_rows, cp_rows = self._build_fixture()
        rules = [
            tp.StopRule(
                name="yield_w2_m20M",
                kind="window_exp_per_cleared",
                window=2,
                max_exp_per_cleared=20_000_000,
                min_pass=4,
                min_window_exp=20_000_000,
            ).to_dict(),
            tp.StopRule(name="base", kind="max_passes", max_passes=40).to_dict(),
        ]
        with tempfile.TemporaryDirectory() as d:
            bench_p = os.path.join(d, "bench.json")
            cp_p = os.path.join(d, "cp.json")
            rules_p = os.path.join(d, "rules.json")
            rep_p = os.path.join(d, "extra.route.json")
            json_out = os.path.join(d, "out.json")
            md_out = os.path.join(d, "out.md")

            with open(bench_p, "w", encoding="utf-8") as f:
                json.dump(base_rows, f)
            with open(cp_p, "w", encoding="utf-8") as f:
                json.dump(cp_rows, f)
            with open(rules_p, "w", encoding="utf-8") as f:
                json.dump(rules, f)
            with open(rep_p, "w", encoding="utf-8") as f:
                json.dump(_make_report("extra", [(5, 1000, 0, 0)]), f)

            rc = tp.main(
                [
                    "--bench",
                    bench_p,
                    "--checkpoints",
                    cp_p,
                    "--rules",
                    rules_p,
                    "--window",
                    "2",
                    "--json",
                    json_out,
                    "--md",
                    md_out,
                ]
            )
            self.assertEqual(rc, 0)
            with open(json_out, encoding="utf-8") as f:
                data = json.load(f)
            self.assertEqual(len(data["menu"]), 2)
            self.assertIn("video", data["curves"])
            with open(md_out, encoding="utf-8") as f:
                md_text = f.read()
            self.assertIn("Decision-32 Stop-Rule Pricing Menu", md_text)
            self.assertIn("video: KiCad-scored pass-cap checkpoints", md_text)
            self.assertIn("Marginal yield between consecutive checkpoints", md_text)

            # Reports-only mode prints to stdout and exercises default_candidate_rules.
            defaults = tp.default_candidate_rules()
            names = [r.name for r in defaults]
            self.assertEqual(len(names), len(set(names)))
            self.assertIn("baseline_default", names)
            buf = io.StringIO()
            with redirect_stdout(buf):
                rc2 = tp.main(["--reports", rep_p])
            self.assertEqual(rc2, 0)
            self.assertIn("### extra", buf.getvalue())

            # CLI validation errors exit with status 2.
            for bad_argv in ([], ["--bench", bench_p, "--window", "0"], ["--bench", rep_p]):
                with redirect_stderr(io.StringIO()):
                    with self.assertRaises(SystemExit) as ctx:
                        tp.main(bad_argv)
                    self.assertEqual(ctx.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
