# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from collections import Counter, defaultdict

from via_mask_attribution import PHASES, ROOT, as_csv, build_windows, partition, strata, study


class ViaMaskAttribution(unittest.TestCase):
    def test_records_precede_the_matching_window(self):
        terminal = 'hr_live_indexed 2 0 0 2 2 3 abc'
        ref = [('endgame', terminal)]
        build = 'hr_via_lanes\tendgame\tcounts'
        self.assertEqual(build_windows(f'{build}\n{terminal}', ref), [0])
        for log in (terminal + 'd', f'{terminal}\n{build}', f'{build}\n{build}\n{terminal}', build):
            with self.subTest(log=log), self.assertRaises(ValueError):
                build_windows(log, ref)

    def test_only_block_time_in_a_positive_window_is_eligible(self):
        mode = dict(phase='second chance', family='second chance')
        block_then_fine = [(0, 0, 1, 70), (8193, 1, 0, 5)]
        line = 'hr_window_clock\tsecond chance\t1000 400 250 100'
        times = partition([line, line], [mode, mode], [block_then_fine, block_then_fine],
                          {0: dict(saved=1), 1: dict(saved=0)})['second chance']
        self.assertEqual(times, Counter(window=2000, forward=1200, block_only=600,
                                        positive_build_block=300, fine_only=200))
        for events, record in [([(0, 0, 1, 70), (5, 1, 0, 5)], line.replace('250 100', '250 0')),
                               (block_then_fine, line.replace('1000', '300')),
                               (block_then_fine, line.replace('second chance', 'endgame'))]:
            with self.subTest(record=record), self.assertRaises(ValueError):
                partition([record], [mode], [events], {})

    def test_density_boundaries_and_zero_savings(self):
        base = dict(cells=100, phase='endgame', hard=1, full_board=1, corridor_on=0,
                    track_disk_cells=1, original_visits=10, saved=0)
        group = list(strata([dict(base, rejected_cells=i) for i in (0, 1, 9, 10)]))
        bins = {r['value']: r for r in group if r['category'] == 'rejection density' and r['phase'] == 'all'}
        self.assertEqual({k: r['builds'] for k, r in bins.items()}, {'<1%': 1, '1–<10%': 2, '>=10%': 1})
        self.assertTrue(all(r['builds_for_half'] == 0 and r['top_decile_saved'] == 0 for r in group))

    def test_reopen_all_builds_and_trials(self):
        builds, clocks = study()
        groups = list(strata(builds))
        for name, rows in [('builds', builds), ('clocks', clocks), ('strata', groups)]:
            self.assertEqual(as_csv(rows).encode(), (ROOT / f'via_mask_attribution_{name}.csv').read_bytes())
        self.assertEqual(sorted(r['build'] for r in builds), list(range(1, 1183)))
        self.assertEqual(len({r['window'] for r in builds}), 1182)
        self.assertEqual(sum(r['settled'] for r in builds), 32881070)
        totals = {r['phase']: r for r in groups if r['category'] == 'total'}
        self.assertEqual([(totals[p]['builds'], totals[p]['saved'], totals[p]['zero_builds'])
                          for p in ['endgame', 'second chance', 'cleanup', 'all']],
                         [(289, 50804437, 57), (456, 62166375, 84), (437, 73373366, 41),
                          (1182, 186344178, 182)])
        self.assertEqual(totals['all']['builds_for_half'], 54)
        for phase, total in totals.items():
            for category in ('rejection density', 'routing and bounds', 'track disk cells'):
                group = [r for r in groups if r['category'] == category and r['phase'] == phase]
                for k in ('builds', 'zero_builds', 'original_visits', 'saved'):
                    self.assertEqual(sum(r[k] for r in group), total[k])
        self.assertEqual([sum(r[k] for r in builds) for k in
                          ('skipped_on_excluded_min', 'skipped_on_excluded_max')], [101084, 102623408])
        trials = defaultdict(dict)
        for r in clocks:
            trials[r['round'], r['engine']][r['phase']] = r
            clock = (r['forward_ns'] + r['fine_backward_ns'] + r['block_backward_ns']) / 1e9
            self.assertAlmostEqual(clock + r['outside_windows_s'], r['phase_s'])
            self.assertLessEqual(r['positive_build_block_ns'], r['block_backward_ns'])
            self.assertAlmostEqual(r['phase_s'] - r['positive_build_block_ns']/1e9, r['phase_floor_s'])
            self.assertAlmostEqual(r['gap_to_half_s'], r['phase_floor_s'] - r['phase_s']/2)
        self.assertEqual(len(trials), 6)
        for trial in trials.values():
            self.assertEqual(set(trial), set(PHASES))
            neg, chance = trial['negotiation'], trial['second chance']
            self.assertEqual(neg['block_backward_ns'], 0)
            self.assertGreater(chance['gap_to_half_s'], 2.88)
            self.assertLess(chance['ceiling_pct'], 35.81)
            self.assertAlmostEqual(neg['phase_s'] + chance['phase_s'],
                                   chance['within_trial_negotiation_plus_second_chance_s'])


if __name__ == '__main__':
    unittest.main()
