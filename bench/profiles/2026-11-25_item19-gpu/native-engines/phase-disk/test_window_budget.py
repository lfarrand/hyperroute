# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from window_budget import reconcile


class WindowBudget(unittest.TestCase):
    def setUp(self):
        self.identities = [(name, (3, 1, 2, 3, 4, count))
                           for name, count in (("negotiate 1", 8193), ("second chance", 8192))]
        self.phases = [dict(phase=name, seconds=1, expansions=ids[-1]+1, coarse_expansions=1)
                       for name, ids in self.identities]
        self.lines = ["hr_window_clock\tnegotiate 1\t3 1 2 3 4 8193 900000000 150000000 700000000 100000000",
                      "hr_window_clock\tsecond chance\t3 1 2 3 4 8192 800000000 200000000 0 0"]

    def test_nested_time_removed_once_and_phases_summed_within_trial(self):
        result = reconcile(self.lines, self.identities, self.phases)
        self.assertAlmostEqual(result["negotiation"]["suffix_speedup_to_halve_phase"], 6)
        self.assertAlmostEqual(result["combined"]["fine_suffix_s"], .6)
        self.assertAlmostEqual(result["combined"]["other_window_s"], .75)
        self.assertAlmostEqual(result["combined"]["outside_windows_s"], .3)
        self.assertIsNone(result["combined"]["suffix_speedup_to_halve_phase"])

    def test_reject_changed_identity_count_clock_or_unmatched_window(self):
        for lines in (self.lines[::-1], self.lines[:1], self.lines * 2,
                      [self.lines[0].replace("150000000", "500000000"), self.lines[1]],
                      [self.lines[0], self.lines[1].replace(" 0 0", " 1 0")]):
            with self.subTest(lines=lines), self.assertRaises(ValueError):
                reconcile(lines, self.identities, self.phases)

    def test_same_net_and_bounds_in_prior_pass_allow_entry_without_counting_coarse_twice(self):
        ids = [self.identities[0], ("negotiate 2",self.identities[1][1]), self.identities[1]]
        lines = [self.lines[0], self.lines[1].replace("second chance","negotiate 2"), self.lines[1]]
        phases = [self.phases[0], dict(self.phases[1],phase="negotiate 2"), self.phases[1]]
        out = reconcile(lines, ids, phases)
        self.assertAlmostEqual(out["negotiation"]["entry_or_suffix_s"],1.2)
        self.assertAlmostEqual(out["second chance"]["entry_or_suffix_s"],0)
        self.assertEqual((out["negotiation"]["entry_starts"],out["negotiation"]["suffix_starts"]), (1, 1))
        self.assertAlmostEqual(out["negotiation"]["entry_or_suffix_speedup_to_halve_phase"], 6)
        self.assertAlmostEqual(out["negotiation"]["mean_setup_budget_us_at_3x_search"], -100000)
        self.assertIsNone(out["second chance"]["mean_setup_budget_us_at_3x_search"])

    def test_overhead_budget_counts_zero_length_suffix_launch(self):
        lines = [self.lines[0].replace("900000000 150000000 700000000 100000000",
                                      "1000000000 0 900000000 0"), self.lines[1]]
        out = reconcile(lines, self.identities, self.phases)
        self.assertAlmostEqual(out["negotiation"]["mean_setup_budget_us_at_3x_search"], 100000)
        zero = [lines[0].replace("900000000 0", "0 0"), lines[1]]
        row = reconcile(zero, self.identities, self.phases)["negotiation"]
        self.assertEqual(row["suffix_starts"], 1)
        self.assertAlmostEqual(row["mean_setup_budget_us_at_3x_search"], -500000)

    def test_mode_budget_uses_whole_selected_windows_and_excludes_nested_coarse_time(self):
        result = reconcile(self.lines, self.identities, self.phases, [1, 0])
        self.assertAlmostEqual(result["negotiation"]["specialised_exclusive_s"], .75)
        self.assertAlmostEqual(result["negotiation"]["specialised_speedup_to_halve_phase"], 3)
        self.assertAlmostEqual(result["negotiation"]["specialised_net_budget_s_at_3x"], 0)
        self.assertIsNone(result["second chance"]["specialised_speedup_to_halve_phase"])
        self.assertAlmostEqual(result["combined"]["specialised_net_budget_s_at_3x"], -.5)
        for invalid in ([1], [1, 1, 1], [1, 3]):
            with self.assertRaises(ValueError):
                reconcile(self.lines, self.identities, self.phases, invalid)
