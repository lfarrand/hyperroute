# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
from math import inf
from tempfile import TemporaryDirectory
import unittest
from pathlib import Path

from device_ownership_budget import (ROOT, command_counts, constraint, joint,
                                     required_rate, write_tables)


class OwnershipTest(unittest.TestCase):
    def test_selected_empty_and_short_windows_and_exact_multiple(self):
        hist = {0: 1, 1: 2, 480: 1, 481: 1, 960: 1}
        self.assertEqual(command_counts(hist, 480), (6, 2))
        self.assertEqual(command_counts(hist, None), (6, 0))
        self.assertEqual(command_counts({}, 480), (0, 0))

    def test_signed_slack_and_unused_refill_axis(self):
        model = dict(commands=2, base_s=12, floor_s=7, eligible_forward_s=4, block_s=2)
        row = constraint(model, 8, {2: 2}, 480, 500_000, 10)
        self.assertLess(row['slack_3x_s'], 0)
        self.assertIsNone(row['start_only_3x_us'])
        self.assertIsNone(row['refill_only_3x_us'])
        self.assertEqual(row['start_only_zero_forward_us'], 500_000)
        self.assertEqual(row['refill_only_zero_forward_us'], inf)
        self.assertEqual(row['required_observed_host_x'], inf)
        self.assertEqual(row['required_free_x'], 4)
        self.assertIsNone(required_rate(4, -1))
        self.assertEqual(required_rate(0, 0), 0)
        with self.assertRaisesRegex(ValueError, '480-pop'):
            constraint(model, 8, {481: 2}, 480, 1, 10)

    def test_a_phase_cutting_the_whole_frontier_is_detected(self):
        model = dict(base_s=11, floor_s=5, eligible_forward_s=4, block_s=4)
        w = constraint(model, 7, {2: 5}, 1, 0, 0)
        p = constraint(model, 8, {10: 1}, 1, 0, 0)
        with self.assertRaisesRegex(ValueError, 'phase cuts'):
            joint({'whole': w, 'negotiation': p})

    def test_raw_trials_reproduce_both_published_tables(self):
        with TemporaryDirectory() as folder:
            write_tables(Path(folder))
            for name, count in [('constraints', 180), ('joint', 60)]:
                file = f'device_ownership_budget_{name}.csv'
                self.assertEqual((Path(folder) / file).read_bytes(), (ROOT / file).read_bytes())
                with (ROOT / file).open() as src:
                    rows = list(csv.DictReader(src))
                self.assertEqual(len(rows), count)
                self.assertEqual(len({(r['engine'], r['trial']) for r in rows}), 6)
                if name == 'joint':
                    self.assertTrue(all(r['failed_3x'] == 'whole' for r in rows))
                    self.assertTrue(all(r['binding_free'] == 'whole' for r in rows))
                    hip = [r for r in rows if r['engine'] == 'hip']
                    fits = [(r['trial'], r['capacity']) for r in hip
                            if r['required_observed_host_x']]
                    self.assertCountEqual(fits, [('1', 'unbounded'), ('2', '16384'),
                                                 ('2', 'unbounded'), ('3', '16384'),
                                                 ('3', 'unbounded')])
                else:
                    hips = [r for r in rows if r['scope'] == 'whole' and r['engine'] == 'hip'
                            and r['placement'] == 'causal' and r['capacity'] == '480']
                    self.assertEqual(len(hips), 3)
                    self.assertTrue(all(int(r['starts']) == 8321 and int(r['refills']) == 1266966
                                        for r in hips))
                    self.assertAlmostEqual(float(hips[0]['slack_3x_s']), -14.723974, places=5)
                    self.assertAlmostEqual(float(hips[0]['required_free_Mpop_s']), 44.190717, places=5)


if __name__ == '__main__':
    unittest.main()
