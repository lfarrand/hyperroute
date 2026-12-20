# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from clock_modes import backward_budget, coverage


class ClockModes(unittest.TestCase):
    def test_backward_budget_retains_mixed_uncertainty(self):
        stages = dict(block_only=6_000_000_000, fine_only=1_000_000_000, mixed=2_000_000_000)
        budget = backward_budget(-3, stages)
        self.assertEqual(budget["required_all_backward_speedup"], 1.5)
        self.assertEqual(budget["headroom_s_with_2x_backward"], 1.5)
        self.assertEqual(budget["headroom_s_with_2x_block_lower"], 0)
        self.assertEqual(budget["headroom_s_with_2x_block_upper"], 1)
        self.assertIsNone(backward_budget(-9, stages)["required_all_backward_speedup"])
        self.assertEqual(backward_budget(1, stages)["required_all_backward_speedup"], 1)

    def test_large_adaptive_partition_excludes_nested_coarse(self):
        ids = [("negotiate 2", (1, 0, 0, 900, 900, 8193)), ("second chance", (2, 0, 0, 2, 2, 4))]
        modes = [dict(phase=phase, net=node, count=count, layers=1, cells=(x+1)*(y+1), adaptive=1, predicted=False)
                 for phase, (node, _, _, x, y, count) in ids]
        phases = [dict(phase=phase, seconds=1., expansions=iden[-1], coarse_expansions=0) for phase, iden in ids]
        lines = ["hr_window_clock\tnegotiate 2\t1 0 0 900 900 8193 1000000 600000 600000 500000",
                 "hr_window_clock\tsecond chance\t2 0 0 2 2 4 10000 2000 0 0"]
        out = coverage(lines, phases, ids, modes, [0, 2], [True, False])
        self.assertEqual(out["cut_ns"]["negotiation"]["large_entry_or_suffix"], 100000)
        self.assertEqual(out["modes"]["second chance"]["fits, adaptive"]["exclusive_ns"], 8000)
        self.assertEqual(out["outcomes"]["second chance"]["failure"]["windows"], 1)
        self.assertEqual(out["replacement_limits"]["negotiation"]["eligible_pops"], 1)
        self.assertEqual(out["replacement_limits"]["negotiation"]["ns_per_eligible_pop"], -499900000)
        self.assertIsNone(out["replacement_limits"]["second chance"]["ns_per_eligible_pop"])
        modes[0]["net"] = 2
        with self.assertRaisesRegex(ValueError, "windows differ"):
            coverage(lines, phases, ids, modes, [0, 2])
