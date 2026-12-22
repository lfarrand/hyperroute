# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline checks for item 181. No router or KiCad calls."""
import json
from pathlib import Path
import sys
import unittest

SWEEP = Path(__file__).resolve().parents[2] / "bench/sweeps/2026-12-19_item181-tiled-yield"
sys.path.insert(0, str(SWEEP))
import replay  # noqa: E402


def passes():
    # Best 12 at pass 6. Pass 10 clears none, pass 11 recovers two.
    counts = [20, 19, 18, 17, 16, 12, 14, 13, 14, 15, 10, 0]
    return [dict(phase=f"negotiate {i}", expansions=10_000_007 + (i == 10),
                 coarse_expansions=7, conflict_nets=count)
            for i, count in enumerate(counts, 1)]


def pair():
    def arm(limit, count, routed):
        return dict(args=replay.COMMON + [str(limit)], yield_stop_exp=limit, pool=replay.POOL,
                    iterations=count, stopped_early=False, passes=passes()[:count],
                    yield_notes=["negotiation stopped after 10 passes on marginal yield"] if limit else [],
                    connections=2916, connections_routed=routed, expansions=count * 12_000_000,
                    score=dict(connections=2916, routed=routed - int(bool(limit))), new_violations=0)

    return dict(tiles=2, kicad="10.0.9", current=arm(replay.LIMIT, 10, 2800), disabled=arm(0, 12, 2802))


class SequentialYield(unittest.TestCase):
    def test_pass_ten_uses_fine_expansions_and_the_best_at_six(self):
        phases = passes()
        phases[5]["expansions"] += 100_000_000  # Pass 9 would exceed the limit.
        trace = replay.trace_for(phases)
        window = replay.windows(trace)[0]
        self.assertEqual((window["first_pass"], window["last_pass"]), (7, 10))
        self.assertEqual((window["previous_best"], window["best"], window["cleared"]), (12, 12, 0))
        self.assertEqual(window["window_effective_exp_per_cleared"], 40_000_001)
        self.assertEqual(replay.decision(trace, replay.LIMIT)["stop_pass"], 10)
        phases[9]["expansions"] -= 1
        self.assertEqual(replay.decision(replay.trace_for(phases), replay.LIMIT)["reason"], "converged")

    def test_exact_cost_per_two_cleared_and_one_more_expansion(self):
        phases = passes()[:10]
        phases[9].update(expansions=50_000_007, conflict_nets=10)
        t = replay.trace_for(phases)
        self.assertEqual(replay.windows(t)[0]["window_effective_exp_per_cleared"], replay.LIMIT)
        self.assertEqual(replay.decision(t, replay.LIMIT)["reason"], "baseline_end")
        phases[9]["expansions"] += 1
        self.assertEqual(replay.decision(replay.trace_for(phases), replay.LIMIT)["reason"], "marginal_yield")

    def test_disabled_and_wide_controls_ignore_yield(self):
        trace = replay.trace_for(passes())
        for limit, wide in [(0, False), (1, True)]:
            control = replay.decision(trace, limit, wide_batch=wide)
            self.assertEqual((control["stop_pass"], control["reason"]), (12, "converged"))

    def test_stall_takes_precedence(self):
        phases = passes()
        phases[3]["conflict_nets"] = 9
        for limit in (0, replay.LIMIT):
            result = replay.decision(replay.trace_for(phases), limit)
            self.assertEqual((result["stop_pass"], result["reason"]), (10, "baseline_stall"))

    def test_signed_differences_and_recoveries(self):
        inputs = pair()
        result = replay.compare(inputs)
        self.assertEqual(result["later_best_improvements"],
                         [dict(pass_number=11, best=10), dict(pass_number=12, best=0)])
        self.assertEqual(result["fine_negotiation_expansions_saved"], 20_000_000)
        self.assertEqual(result["total_expansions_saved"], 24_000_000)
        self.assertEqual(result["router_connections_lost"], 2)
        self.assertEqual(result["kicad_connections_lost"], 3)
        inputs["current"]["expansions"] += 30_000_000
        self.assertEqual(replay.compare(inputs)["total_expansions_saved"], -6_000_000)

    def test_reject_incompatible_or_incomplete_arms(self):
        for change in (dict(args=["--wide-batch"]), dict(yield_stop_exp=0),
                       dict(pool=replay.POOL + 1), dict(new_violations=1),
                       dict(stopped_early=True), dict(iterations=9), dict(yield_notes=[])):
            data = pair()
            data["current"].update(change)
            with self.subTest(change=change), self.assertRaises(ValueError):
                replay.compare(data)
        for change in (dict(phase="negotiate 3"), dict(conflict_nets=-1),
                       dict(coarse_expansions=50_000_000), dict(expansions=20_000_000)):
            data = pair()
            data["current"]["passes"][0].update(change)
            with self.subTest(change=change), self.assertRaises(ValueError):
                replay.compare(data)
        data = pair()
        data["disabled"].update(passes=passes()[:11], iterations=11)
        with self.assertRaises(ValueError):
            replay.compare(data)

    def test_saved_screen_excludes_wide_and_never_assumes_zero_coarse(self):
        data = replay.saved_screen()
        self.assertEqual(data, json.loads((SWEEP / "screen.json").read_text(encoding="utf-8")))
        self.assertEqual([r["first_possible_window"]["last_pass"] for r in data["runs"]],
                         [22, 17, 26, 21, 24])
        phases = passes()
        del phases[0]["coarse_expansions"]
        with self.assertRaises(KeyError):
            replay.trace_for(phases)

    def test_saved_four_pairs_replay_and_match_summary(self):
        summary = replay.summarize_all(SWEEP)
        self.assertEqual(summary, json.loads((SWEEP / "summary.json").read_text(encoding="utf-8")))
        self.assertEqual(
            [(b["tiles"], b["stop_pass"], b["disabled_passes"], b["reason"]) for b in summary["boards"]],
            [
                (2, 18, 40, "marginal_yield"),
                (4, 29, 37, "marginal_yield"),
                (8, 22, 37, "marginal_yield"),
                (16, 40, 40, "baseline_end"),
            ],
        )
        self.assertEqual(summary["totals"]["new_violations_current"], 0)
        self.assertEqual(summary["totals"]["new_violations_disabled"], 0)
        self.assertEqual(summary["totals"]["kicad_connections_lost"], -59)
        self.assertEqual(summary["totals"]["total_expansions_saved"], 4_643_074_546)


if __name__ == "__main__":
    unittest.main()
