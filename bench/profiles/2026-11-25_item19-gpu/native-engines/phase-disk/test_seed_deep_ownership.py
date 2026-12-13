# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
from itertools import combinations, product
from pathlib import Path
import unittest

from seed_deep_ownership import joint_selection, records, shortest_prefix


class DeepOwnership(unittest.TestCase):
    def test_minimum_agrees_with_exhaustive_subsets(self):
        windows = {'a': [(2, 0), (5, 1)], 'b': [(3, 2), (1, 3)], 'c': [(7, 4)]}
        options = [(ns, i, phase) for phase, rows in windows.items() for ns, i in rows]
        for a, b, whole in product((0, 4, 7), (0, 2, 4), (0, 5, 11, 18)):
            minimum = next(n for n in range(len(options)+1)
                if any(sum(ns for ns, _, _ in subset) >= whole and
                       sum(ns for ns, _, phase in subset if phase == 'a') >= a and
                       sum(ns for ns, _, phase in subset if phase == 'b') >= b
                       for subset in combinations(options,n)))
            selected = joint_selection(windows, {'a': a, 'b': b, 'whole': whole})
            self.assertEqual(len(selected), minimum)
            self.assertEqual(len({i for _,i in selected}), minimum)
            self.assertGreaterEqual(sum(ns for ns,_ in selected), whole)
            for phase, needed in [('a', a), ('b', b)]:
                self.assertGreaterEqual(sum(ns for ns,i in selected if (ns,i) in windows[phase]), needed)

    def test_equal_cost_tie_and_unreachable_target(self):
        self.assertEqual(joint_selection({'a': [(2,3),(2,1)]}, {'a':2,'whole':2}), [(2,1)])
        self.assertEqual(shortest_prefix([],0), 0)
        with self.assertRaises(ValueError):
            joint_selection({'a': [(8,1)]}, {'a':1,'whole':9})
        with self.assertRaises(ValueError):
            joint_selection({'a': [], 'b':[(10,2)]}, {'a':1,'whole':4})

    def test_all_six_source_trials_and_published_table(self):
        rows = list(records())
        with Path(__file__).with_name('seed_deep_ownership.csv').open() as source:
            self.assertEqual(list(csv.DictReader(source)), [{k:str(v) for k,v in r.items()} for r in rows])
        whole = [r for r in rows if r['scope']=='whole']
        self.assertEqual(len(rows),18)
        self.assertEqual([r['min_windows_for_all_targets'] for r in whole], [1595,1553,1576,1414,1369,1396])
        self.assertTrue(all(r['windows']==22410 and r['windows_with_suffix']==7205 for r in whole))
        self.assertTrue(all(r['instant_prefix_floor_s']>r['target_s'] for r in rows))
