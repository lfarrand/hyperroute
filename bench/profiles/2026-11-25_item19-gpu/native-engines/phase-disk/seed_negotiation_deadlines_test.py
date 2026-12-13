# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the negotiation deadline bound against independent interval enumeration."""
import csv
from io import StringIO
from itertools import product
import unittest

from seed_negotiation_deadlines import Batch, ROOT, comparisons, earliest_finish, priced_passes


def enumerate_intervals(batches, workers, ahead, speed):
    commit = [0]
    for end, batch in enumerate(batches):
        due = commit[end] + batch.master_ns
        for start in range(end + 1):
            issue = commit[max(0, start - ahead)]
            service = sum(b.suffix_ns for b in batches[start:end + 1])
            due = max(due, issue + service / (workers * speed))
        issue = commit[max(0, end - ahead)]
        commit.append(max(due, issue + batch.longest_net_ns / speed))
    return commit[-1]


class NegotiationDeadlines(unittest.TestCase):
    def test_all_intervals(self):
        kinds = (Batch(0, 0, 0), Batch(8, 0, 0), Batch(0, 12, 12), Batch(3, 20, 7))
        for batches in product(kinds, repeat=4):
            for workers, ahead, speed in product((1, 2, 7), (0, 1, 3, 14), (1, 3)):
                self.assertAlmostEqual(earliest_finish(batches, workers, ahead, speed),
                                       enumerate_intervals(batches, workers, ahead, speed))

    def test_single_net_and_parallel_capacity(self):
        self.assertEqual(earliest_finish([Batch(0, 90, 90)], 7, 14, 3), 30)
        self.assertEqual(earliest_finish([Batch(0, 90, 10)], 2, 0, 3), 15)

    def test_issue_horizon_and_pass_reset(self):
        lead, deep = Batch(100, 0, 0), Batch(0, 100, 100)
        self.assertEqual(earliest_finish([lead, deep], 1, 0, 1), 200)
        self.assertEqual(earliest_finish([lead, deep], 1, 1, 1), 100)
        phases = {'first': [[[0]]], 'second': [[[1]]]}
        passes, work = priced_passes(phases, [(100, 0, 0, 0), (100, 0, 100, 0)],
                                     {1: {'cost': 100}}, 'cost', {p: 1e-7 for p in phases})
        self.assertEqual(work, 100)
        self.assertEqual(sum(max(serial, earliest_finish(batches, 1, 1, 1))
                             for serial, batches in passes), 200)

    def test_nested_clocks_and_outside_window_time(self):
        args = ({'pass': [[[0, 1], [2]]]}, [(100, 20, 80, 10), (20, 0, 5, 0), (90, 10, 40, 10)])
        rows = {0: {'n': 70}, 2: {'n': 30}}
        passes, work = priced_passes(*args, rows, 'n', {'pass': 250e-9})
        self.assertEqual((passes, work), ([(150, [Batch(110, 100, 70)])], 100))
        with self.assertRaisesRegex(ValueError, 'pass'):
            priced_passes(*args, rows, 'n', {'pass': 180e-9})
        with self.assertRaisesRegex(ValueError, 'suffix'):
            priced_passes(*args, {0: {'n': 80}}, 'n', {'pass': 250e-9})

    def test_empty_and_invalid(self):
        self.assertEqual(earliest_finish([], 1, 0, 1), 0)
        for w, h, v in [(0, 1, 1), (1, -1, 1), (1, 0, 0), (1, 0, float('nan'))]:
            with self.assertRaises(ValueError):
                earliest_finish([], w, h, v)
        with self.assertRaises(ValueError):
            earliest_finish([Batch(0, 20, 30)], 2, 0, 1)

    def test_archived_trials(self):
        rows = list(comparisons())
        self.assertEqual(len(rows), 432)
        buf = StringIO()
        writer = csv.DictWriter(buf, rows[0], lineterminator='\n')
        writer.writeheader()
        writer.writerows(rows)
        self.assertEqual(buf.getvalue().encode(), (ROOT / 'seed_negotiation_deadlines.csv').read_bytes())
        at_floor = [r for r in rows if (r['workers'], r['earlier_batches'], r['worker_speed']) == (4, 8, 1)]
        self.assertEqual(len(at_floor), 6)
        self.assertTrue(all(r['exposed_negotiation_s'] < 1e-8 for r in at_floor))
        self.assertEqual(sum(r['whole_floor_other_3x_s'] > 41.997 for r in at_floor), 3)
        self.assertTrue(all(r['second_chance_3x_shortfall_s'] > 0 for r in rows))


if __name__ == '__main__':
    unittest.main()
