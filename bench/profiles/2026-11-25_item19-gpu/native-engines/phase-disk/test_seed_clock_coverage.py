# SPDX-License-Identifier: AGPL-3.0-or-later
from collections import Counter
from tempfile import TemporaryDirectory
from pathlib import Path
import unittest

from seed_clock_coverage import CAP, ROOT, eligible_pool, fit, prefix_upper, study, write_csv


class SeedClockCoverageTest(unittest.TestCase):
    def test_nested_split_zero_and_complete_window(self):
        # A 480-pop prefix cannot overlap the tail starting at expansion 8193.
        self.assertEqual(prefix_upper(8193, 480, 2000, 500, 1400, 200), 300)
        self.assertEqual(prefix_upper(8192, 480, 2000, 500, 0, 0), 1500)
        self.assertEqual(prefix_upper(348, 348, 2000, 500, 0, 0), 1500)
        self.assertEqual(prefix_upper(8193, 0, 2000, 500, 1400, 200), 0)
        for args in [(100, 101, 1000, 0, 0, 0), (100, 1, 1000, 0, 1, 0),
                     (10000, 100, 1000, 500, 800, 100), (10000, CAP+1, 1000, 0, 0, 0)]:
            with self.assertRaises(ValueError):
                prefix_upper(*args)

    def test_current_and_future_counts_cannot_create_entry(self):
        keys = [(4, 1, 1, 2, 2, 9000), (4, 1, 1, 2, 2, 1), (4, 1, 1, 2, 2, 10000),
                (4, 1, 1, 3, 3, 20), (4, 1, 1, 2, 2, 5)]
        cases = [('negotiate 1', key) for key in keys]
        modes = [dict(ordinal=i, phase=p, net=k[0], count=k[-1], layers=4, disk=1, neck=0, count_dom=0)
                 for i, (p, k) in enumerate(cases)]
        found = eligible_pool(cases, modes)['negotiation']
        self.assertEqual([(r['window'], r['prior_pops']) for r in found], [(1, 9000), (3, 10000), (4, 10000)])

    def test_selector_reads_only_entry_facts(self):
        def row(n, committed):
            return dict(seed_keys=n, centers=5, prior_pops=9000, committed=committed)
        rule = fit([row(8, 50), row(20, 300)])
        self.assertEqual(str(rule), 'seed_keys >= 20')
        self.assertTrue(rule.select({'seed_keys': 20}))
        self.assertFalse(rule.select(row(8, 480)))
        self.assertEqual(str(fit([row(8, 1), row(20, 23)])), 'none')

    def test_reopen_all_trials_and_decisions(self):
        windows, gaps = study()
        with TemporaryDirectory() as tmp:
            for name, rows in [('seed_clock_coverage.csv', windows), ('seed_clock_coverage_gaps.csv', gaps)]:
                path = Path(tmp)/name
                write_csv(path, rows)
                self.assertEqual(path.read_bytes(), (ROOT/name).read_bytes())
        self.assertEqual(len({(r['round'], r['engine'], r['window'], r['arm']) for r in windows}), 288)
        self.assertEqual(len(gaps), 156)
        sample = [r for r in windows if (r['round'], r['engine']) == (1, 'cpu')]
        self.assertEqual(sum(r['committed'] for r in sample if r['arm'] == 'full'), 7471)
        self.assertEqual(sum(r['committed'] for r in sample if r['arm'] == 'ring'), 933)
        test = [r for r in sample if r['split'] == 'test' and r['arm'] == 'full']
        selected = [r for r in test if r['selected']]
        self.assertEqual([r['window'] for r in selected], [20316, 20361, 20404])
        self.assertEqual(sum(r['committed'] for r in selected), 1204)
        self.assertEqual(sum(r['short_window'] for r in selected), 1)
        self.assertEqual(Counter((r['selected'], r['half_command']) for r in test),
                         {(1, 1): 3, (0, 1): 5, (0, 0): 4})
        self.assertEqual([(r['window'], r['selected']) for r in sample
                          if r['arm'] == 'full' and r['short_window']],
                         [(7971, 0), (16982, 0), (20316, 1), (20830, 0), (21004, 0)])
        self.assertFalse(any(r['selected'] or r['half_command'] for r in sample if r['arm'] == 'ring'))
        bounds = Counter()
        for r in windows:
            if r['arm'] == 'full':
                bounds[r['engine'], r['round'], r['phase']] += r['prefix_upper_ns']
        self.assertEqual([(bounds[e, n, 'negotiation'], bounds[e, n, 'second chance'])
                          for e in ('hip', 'cpu') for n in (1, 2, 3)],
                         [(13398800, 21577200), (12861900, 20077700), (12594800, 20843600),
                          (13619800, 22230000), (13926900, 21863100), (12416400, 21222700)])
        first = [r for r in gaps if (r['round'], r['engine']) == (1, 'cpu')]
        self.assertEqual(sum(r['windows'] for r in first), 6048+272-24)
        self.assertEqual(sum(r['short_windows'] for r in first), 846)
        self.assertTrue(all(0 <= r['prefix_upper_ns'] <= r['window_eligible_ns'] for r in gaps + windows))
        denied, = [r for r in sample if r['window'] == 4956 and r['arm'] == 'full']
        self.assertEqual((denied['proposed'], denied['committed']), (480, 222))


if __name__ == '__main__':
    unittest.main()
