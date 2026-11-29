# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from seed_selector_budget import ROOT, contribution, records, write_csv


class SelectorBudgetTest(unittest.TestCase):
    def test_per_window_charges_with_optional_and_mandatory_entries(self):
        row = {'window_pops': 8193}
        clock = (3_000_000, 500_000, 2_000_000, 200_000)
        known = contribution(row, {'committed': 222}, True, clock, 'prefix', 480, 1000, 100)
        self.assertEqual((known['holdout_pops'], known['holdout_refills'], known['holdout_ns']),
                         (222, 0, 700000))
        self.assertAlmostEqual(known['best_net_instant_s'], -0.0003)
        unknown = contribution(row, None, None, clock, 'prefix', 480, 1000, 100)
        self.assertEqual((unknown['unobserved_pops'], unknown['best_net_instant_s']), (480, 0))
        window = contribution(row, None, None, clock, 'window', 4096, 1000, 100)
        self.assertEqual((window['unobserved_refills'], window['unobserved_pops']), (2, 8193))
        self.assertAlmostEqual(window['best_net_instant_s'], 0.0025 - 0.0012)

    def test_complete_six_trial_score_and_gap_bounds(self):
        rows = records()
        with TemporaryDirectory() as tmp:
            dst = Path(tmp) / 'seed_selector_budget.csv'
            write_csv(dst, rows)
            self.assertEqual(dst.read_bytes(), (ROOT / dst.name).read_bytes())
        self.assertEqual(len({tuple(r[k] for k in ('trial', 'engine', 'ownership', 'arm',
                                                   'capacity', 'scope')) for r in rows}), 216)
        with (ROOT / 'seed_clock_coverage.csv').open() as f:
            sample = list(csv.DictReader(f))
        with (ROOT / 'seed_clock_coverage_gaps.csv').open() as f:
            gaps = list(csv.DictReader(f))
        independent = {}
        for r in rows:
            trial, mode, phase = str(r['trial']), r['engine'], r['scope']
            self.assertLessEqual(r['with_unknown_free_3x_floor_s'],
                                 r['with_unknown_charged_3x_floor_s'] + 1e-10)
            self.assertLessEqual(r['all_pool_free_instant_floor_s'],
                                 r['with_unknown_free_instant_floor_s'] + 1e-10)
            if r['arm'] == 'ring':
                self.assertEqual((r['holdout_starts'], r['unobserved_starts']), (0, 0))
                self.assertAlmostEqual(r['with_unknown_charged_3x_floor_s'],
                                       r['measured_s'] - r['block_s'] / 2)
                continue
            if r['ownership'] == 'window':
                if phase == 'whole':
                    self.assertEqual((r['holdout_pops'], r['unobserved_pops']), (613803, 261829333))
                    if r['capacity'] == '480':
                        self.assertEqual((r['holdout_refills'], r['unobserved_refills']), (1277, 543756))
                    if r['capacity'] == 'unbounded':
                        self.assertEqual((r['holdout_refills'], r['unobserved_refills']), (0, 0))
                continue
            def in_scope(s):
                return (s['round'], s['engine']) == (trial, mode) and (phase == 'whole' or s['phase'] == phase)
            known = [s for s in sample if in_scope(s) and s['arm'] == 'full']
            missing = [s for s in gaps if in_scope(s)]
            entered = [s for s in known if s['split'] == 'test' and int(s['selected'])]
            post_fit = [s for s in missing if int(s['after_fit'])]
            self.assertEqual(r['holdout_ns'], sum(int(s['prefix_upper_ns']) for s in entered))
            self.assertEqual(r['unobserved_ns'], sum(int(s['prefix_upper_ns']) for s in post_fit))
            self.assertEqual(r['unobserved_pops'], sum(int(s['prefix_pop_upper']) for s in post_fit))
            self.assertEqual(r['unobserved_starts'], sum(int(s['windows']) for s in post_fit))
            self.assertEqual(r['all_pool_ns'], sum(int(s['prefix_upper_ns']) for s in known + missing))
            self.assertGreater(r['all_pool_free_instant_floor_s'], r['target_s'])
            if phase == 'whole':
                self.assertEqual((r['holdout_starts'], r['holdout_pops']), (3, 1204))
                independent[(trial, mode)] = r['with_unknown_free_3x_floor_s']
        self.assertEqual({k: round(v, 3) for k, v in independent.items()},
                         {('1', 'hip'): 110.939, ('1', 'cpu'): 110.307, ('2', 'cpu'): 111.056,
                          ('2', 'hip'): 105.843, ('3', 'hip'): 104.184, ('3', 'cpu'): 105.435})


if __name__ == '__main__':
    unittest.main()
