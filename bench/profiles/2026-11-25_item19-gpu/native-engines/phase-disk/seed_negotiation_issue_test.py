# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
from io import StringIO
import unittest

from seed_negotiation_deadlines import Batch, earliest_finish, ROOT
from seed_negotiation_issue import compare, jobs_for_pass, ordered_finish, releases, Window


class NegotiationIssue(unittest.TestCase):
    def test_first_usable_epoch(self):
        epochs = [2, 5, 5, 8, 12]
        self.assertEqual(releases(epochs, 4, 5, 14), 1)
        self.assertEqual(releases(epochs, 4, 5, 2), 2)
        self.assertEqual(releases(epochs, 4, 11, 14), 4)
        self.assertEqual(releases(epochs, 4, 15, 14), 4)
        self.assertEqual(releases(epochs, 4, 0, 0), 4)

    def test_prior_unselected_window_limits_whole_net(self):
        group = [[], [], [[Window(0, 1, False, 9, 9), Window(1, 1, True, 0, 0)]]]
        args = [([0, 5, 10]), group, {1: 4}, 2, True]
        self.assertEqual(jobs_for_pass(*args, False)[2], [[(0, 4)]])
        self.assertEqual(jobs_for_pass(*args, True)[2], [[(2, 4)]])

    def test_all_capacity_intervals(self):
        master = [5, 12, 9, 11]
        jobs = [[[(0, 17)]], [[(1, 7), (0, 8)]], [[(0, 9)], [(1, 15)]],
                [[(1, 6), (3, 10)], [(2, 20)], [(2, 7)]]]
        for workers in (1, 2, 7, None):
            retire = [0]
            for b, chains in enumerate(jobs):
                minimum = retire[-1] + master[b]
                for chain in chains:
                    for p, (release, _) in enumerate(chain):
                        minimum = max(minimum, retire[release] + sum(t for _, t in chain[p:]) / 3)
                if workers is not None:
                    for k in range(b+1):
                        demand = sum(t for group in jobs[:b+1] for c in group for r, t in c if r >= k)
                        minimum = max(minimum, retire[k] + demand / (3 * workers))
                retire.append(minimum)
            self.assertAlmostEqual(ordered_finish(master, jobs, workers, 3), retire[-1])

    def test_window_chain_and_horizon(self):
        m = [10, 10, 10]
        jobs = [[], [], [[(0, 18), (2, 13), (0, 12)]]]
        self.assertEqual(ordered_finish(m, jobs, None, 1), 45)
        for horizon in (0, 1, 3):
            batches = [Batch(2, 0, 0), Batch(3, 23, 15), Batch(4, 25, 25)]
            j = [[], [[(max(0, 1-horizon), 15)], [(max(0, 1-horizon), 8)]],
                 [[(max(0, 2-horizon), 25)]]]
            for workers in (1, 4):
                self.assertEqual(ordered_finish([2, 3, 4], j, workers, 1),
                                 earliest_finish(batches, workers, horizon, 1))
        with self.assertRaisesRegex(ValueError, 'release'):
            ordered_finish([2], [[[(1, 4)]]], 2, 1)

    def test_all_rows_and_optimistic_floor(self):
        rows = list(compare(ROOT/'studypc-negotiation-snapshot.zip'))
        self.assertEqual(len(rows), 840)
        b = StringIO()
        out = csv.DictWriter(b, rows[0], lineterminator='\n')
        out.writeheader()
        out.writerows(rows)
        self.assertEqual(b.getvalue().encode(), (ROOT/'seed_negotiation_issue.csv').read_bytes())
        best = [r for r in rows if r['private_ripups'] and not r['one_snapshot_per_net']
                and r['workers'] == 'unlimited' and r['max_lead_batches'] == 14]
        self.assertEqual(len(best), 6)
        self.assertTrue(all(r['early_windows'] == 1867 and
                            r['negotiation_floor_s'] > r['negotiation_target_s'] + 11 and
                            r['whole_floor_other_instant_s'] > 62 for r in best))


if __name__ == '__main__':
    unittest.main()
