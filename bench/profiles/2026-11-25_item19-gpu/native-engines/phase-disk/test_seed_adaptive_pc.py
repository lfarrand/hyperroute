# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reproduce the resident screen and check attribution for brief trials."""
import csv
import unittest

from seed_adaptive_pc import ROOT, budget_comparison, host_observations, trials


class StudyPCResident(unittest.TestCase):
    interval = dict(start='2026-11-28T12:00:01Z', end='2026-11-28T12:00:03Z', arm='cpu')

    def sample(self, second, *jobs):
        return dict(utc=f'2026-11-28T12:00:0{second}Z', owner=10, alive=True, jobs=list(jobs))

    def test_only_concurrent_owned_executable_counts(self):
        cpu = dict(owned=True, name='resident-cpu.exe', ancestry=[12, 10])
        other = dict(owned=False, name='hyperroute.exe', ancestry=[22, 21])
        samples = [self.sample(0, cpu, other), self.sample(1, other), self.sample(2, cpu),
                   self.sample(3, cpu, other), self.sample(4, cpu), dict(observer_error=True)]
        self.assertEqual(host_observations(self.interval, samples, 10),
                         dict(owned_polls=2, overlap_polls=1, foreign_interval_polls=2))
        self.assertEqual(host_observations(self.interval, [], 10)['owned_polls'], 0)

    def test_inconsistent_owner_rejected(self):
        wrong = dict(owned=True, name='resident-cpu.exe', ancestry=[12])
        with self.assertRaisesRegex(ValueError, 'ancestry'):
            host_observations(self.interval, [self.sample(2, wrong)], 10)

    def test_archived_outputs_and_table(self):
        rows = list(trials(ROOT / 'studypc-adaptive-resident.zip'))
        with (ROOT / 'seed_adaptive_pc.csv').open(newline='') as stream:
            self.assertEqual(list(csv.DictReader(stream)), [{k: str(v) for k, v in row.items()} for row in rows])
        budgets = list(budget_comparison(rows))
        self.assertEqual(len(budgets), 12)
        self.assertTrue(all(row['one_window_minus_all_allowance_s'] > 0 for row in budgets))
        with (ROOT / 'seed_adaptive_pc_budget.csv').open(newline='') as stream:
            self.assertEqual(list(csv.DictReader(stream)), [{k: str(v) for k, v in row.items()} for row in budgets])
