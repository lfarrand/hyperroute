# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
import json
import unittest

from whole_window_budget import PREFIX_CAP, ROOT, budget, host_limit, partition, study


class WholeWindowBudgetTest(unittest.TestCase):
    def test_reproduce_studypc_trials(self):
        self.assertEqual(study(), json.loads((ROOT/'studypc-whole-window-budget.json').read_bytes()))

    def test_limit_agrees_with_completed_native_prefixes(self):
        with (ROOT / 'studypc-fused-bound-runs.csv').open() as source:
            rows = list(csv.DictReader(source))
        self.assertEqual({int(r['pops']) for r in rows if int(r['stop']) == 0}, {PREFIX_CAP})
        self.assertTrue(all(int(r['pops']) <= PREFIX_CAP for r in rows))

    def test_separate_backward_from_selected_suffix(self):
        key = (1, 0, 0, 10, 10, 8200)
        windows = [('endgame', key), ('endgame', key)]
        clock = 'hr_window_clock\tendgame\t1 0 0 10 10 8200 800 300 150 100'
        calls = [(8, 0, 1, 1), (8194, 1, 1, 3)]
        grouped = partition(windows, [calls, calls], [clock, clock])['endgame']
        self.assertEqual(grouped['forward_ns'], 1000)
        self.assertEqual(grouped['selected_ns'], 550)
        self.assertEqual(grouped['selected_commands'], 1 + 18)
        self.assertEqual(grouped['block_only'], 400)
        self.assertEqual(grouped['fine_only'], 200)

    def test_required_capacity_counts_each_window(self):
        model = budget(10, 6, 2, 4, 7)
        hist = {0: 1, 4: 1, 7: 1}
        result = host_limit(hist, model, 7, 1e6, 1e6)
        self.assertEqual(result['minimum_cap_at_infinite_forward'], 4)
        self.assertEqual(result['required_forward_x_one_command_per_window'], 6)
        self.assertIsNone(host_limit(hist, model, 5, 1e6, 1e6)['minimum_cap_at_infinite_forward'])
