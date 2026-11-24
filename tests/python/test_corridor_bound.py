# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Regression tests for bench/sweeps/2026-11-24_item12-corridors/analyse_corridors.py."""
import contextlib
import importlib.util
import io
import json
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
SWEEP_DIR = os.path.join(ROOT, "bench", "sweeps", "2026-11-24_item12-corridors")
SCRIPT = os.path.join(SWEEP_DIR, "analyse_corridors.py")


def _load_module():
    spec = importlib.util.spec_from_file_location("analyse_corridors", SCRIPT)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


ac = _load_module()


def _domain(conf_srch, conf_exp, max_cell, o_srch, o_net, u_span, u_conc, n_span, n_conc, d_span, d_conc, b_span, b_conc):
    return {
        "confined_searches": conf_srch,
        "confined_expansions": conf_exp,
        "max_cell_expansions": max_cell,
        "oracle_search_span_8": o_srch,
        "oracle_net_span_8": o_net,
        "unordered_span_8": u_span,
        "unordered_concurrent_expansions": u_conc,
        "net_ordered_span_8": n_span,
        "net_ordered_concurrent_expansions": n_conc,
        "fixed_order_dag_span_8": d_span,
        "fixed_order_dag_concurrent_expansions": d_conc,
        "fixed_order_batch_span_8": b_span,
        "fixed_order_batch_concurrent_expansions": b_conc,
    }


def _sample_report():
    return {
        "input": "/tmp/demo_board.dsn",
        "grid_um": 100.0,
        "grid_nx": 500,
        "grid_ny": 400,
        "connections": 50,
        "connections_routed": 49,
        "connections_off_board": 0,
        "iterations": 2,
        "expansions": 1500,
        "phases": [
            {"phase": "setup", "expansions": 0},
            {
                "phase": "negotiate 1",
                "expansions": 800,
                "conflict_nets": 4,
                "batched_nets": 20,
                "batches": 2,
                "solo_reroutes": 0,
                "corridors": {
                    "searches": 8,
                    "expansions": 800,
                    "corridor_searches": 6,
                    "corridor_expansions": 600,
                    "window_searches": 2,
                    "window_expansions": 200,
                    "full_board_searches": 0,
                    "full_board_expansions": 0,
                    "max_search_expansions": 120,
                    "max_net_expansions": 150,
                    "strict_corridor": _domain(6, 600, 300, 300, 300, 320, 480, 320, 480, 350, 450, 400, 400),
                    "confined_domain": _domain(8, 800, 200, 200, 200, 200, 800, 220, 760, 240, 720, 260, 700),
                    "expanded_footprint": _domain(8, 800, 160, 160, 160, 160, 800, 170, 800, 180, 780, 200, 750),
                    "path_footprint": _domain(8, 800, 120, 120, 150, 125, 800, 150, 800, 160, 800, 180, 780),
                },
            },
            {
                "phase": "negotiate 2",
                "expansions": 400,
                "conflict_nets": 0,
                "batched_nets": 4,
                "batches": 2,
                "solo_reroutes": 1,
                "corridors": {
                    "searches": 4,
                    "expansions": 400,
                    "corridor_searches": 2,
                    "corridor_expansions": 200,
                    "window_searches": 1,
                    "window_expansions": 100,
                    "full_board_searches": 1,
                    "full_board_expansions": 100,
                    "max_search_expansions": 140,
                    "max_net_expansions": 160,
                    "strict_corridor": _domain(2, 200, 300, 300, 300, 300, 200, 300, 200, 300, 200, 300, 200),
                    "confined_domain": _domain(3, 300, 220, 220, 220, 240, 260, 250, 240, 260, 220, 280, 200),
                    "expanded_footprint": _domain(4, 400, 180, 180, 180, 190, 340, 200, 320, 210, 300, 220, 280),
                    "path_footprint": _domain(4, 400, 140, 140, 160, 150, 360, 160, 350, 170, 340, 180, 320),
                },
            },
            {"phase": "endgame", "expansions": 300},
        ],
    }


class CorridorBoundTests(unittest.TestCase):
    def test_analyse_report_aggregates_passes_and_free_pass1(self):
        rep = _sample_report()
        s = ac.analyse_report(rep)
        self.assertEqual(s["board"], "demo_board")
        self.assertEqual(s["total_expansions"], 1500)
        self.assertEqual(s["negotiation_expansions"], 1200)
        self.assertEqual(s["pass1_expansions"], 800)
        self.assertEqual(s["passes_2_to_n_expansions"], 400)
        self.assertEqual(s["corridor_expansions"], 800)
        self.assertEqual(s["window_expansions"], 300)
        self.assertEqual(s["full_board_expansions"], 100)

        cd = s["domains"]["confined_domain"]
        self.assertEqual(cd["confined_expansions"], 1100)
        # fixed_order_dag span = 240 + 260 = 500 -> 1200 / 500 = 2.4x
        self.assertAlmostEqual(cd["rules"]["fixed_order_dag"]["negotiation_speedup_8"], 2.4)
        # run speedup = 1500 / (500 + 300) = 1.875x
        self.assertAlmostEqual(cd["rules"]["fixed_order_dag"]["run_speedup_8"], 1.875)
        # free pass 1 span = max(ceil(800/8)=100, max_net=150) = 150; + 260 = 410
        self.assertEqual(cd["rules"]["fixed_order_dag"]["span_8_with_free_pass1"], 410)
        self.assertAlmostEqual(cd["rules"]["fixed_order_dag"]["negotiation_speedup_8_with_free_pass1"], round(1200 / 410, 4))

    def test_free_pass1_concurrency_respects_sequential_net_work(self):
        rep = _sample_report()
        for largest, expected in [(800, 0), (650, 300), (400, 800)]:
            with self.subTest(largest=largest):
                # With 650 expansions on one net, the other 150 can overlap at
                # most 150 of its expansions. The remaining 500 must run alone.
                rep["phases"][1]["corridors"]["max_net_expansions"] = largest
                summary = ac.analyse_report(rep)
                rule = summary["domains"]["confined_domain"]["rules"]["fixed_order_dag"]
                # The second pass contributes 220 scheduled concurrent expansions.
                self.assertEqual(rule["concurrent_pct_8_with_free_pass1_upper_bound"],
                                 round(100 * (expected + 220) / 1200, 2))

    def test_validation_rejects_missing_or_mismatched_corridors(self):
        with self.assertRaises(ValueError):
            ac.analyse_report({"expansions": 100, "phases": [{"phase": "endgame", "expansions": 100}]})
        with self.assertRaises(ValueError):
            ac.analyse_report({"expansions": 100, "phases": [{"phase": "negotiate 1", "expansions": 100}]})
        bad = _sample_report()
        bad["phases"][1]["corridors"]["expansions"] = 799
        with self.assertRaises(ValueError):
            ac.analyse_report(bad)

    def test_helpers_handle_zero_work(self):
        self.assertEqual(ac.free_pass1_span_8({"expansions": 0, "max_net_expansions": 0}), 0)
        self.assertIsNone(ac.speedup(0, 10))
        self.assertIsNone(ac.speedup(10, 0))
        self.assertEqual(ac.pct(5, 0), 0.0)
        self.assertEqual(ac.fmt_x(None), "n/a")

    def test_cli_writes_json_and_prints_markdown_table(self):
        with tempfile.TemporaryDirectory() as td:
            in_json = os.path.join(td, "demo_board.json")
            out_json = os.path.join(td, "summary.json")
            with open(in_json, "w", encoding="utf-8") as f:
                json.dump(_sample_report(), f)
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc = ac.main([in_json, "--json", out_json])
            self.assertEqual(rc, 0)
            self.assertIn("| demo_board |", buf.getvalue())
            with open(out_json, encoding="utf-8") as f:
                saved = json.load(f)
            self.assertEqual(len(saved["boards"]), 1)
            self.assertEqual(saved["boards"][0]["board"], "demo_board")


if __name__ == "__main__":
    unittest.main()
