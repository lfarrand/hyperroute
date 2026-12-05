# SPDX-License-Identifier: AGPL-3.0-or-later
from collections import Counter
from dataclasses import replace
import unittest
from zipfile import ZipFile

from corner_batch_bound import as_csv
from seed_geometry_cache import ARCHIVE, ROOT, Check, boundaries, replay, streams, tables


class SeedGeometryCacheTest(unittest.TestCase):
    def test_separate_boolean_answers_and_fail_closed(self):
        a = Check('test', 1, 1, 2, 3, 0, 0, 1, 4, 100)
        denied = replace(a, allowed=0)
        changes = [replace(denied, net=3), replace(denied, node=103, target=104),
                   replace(denied, direction=4, target=2), replace(denied, terminal=1)]
        counts = replay([a, *changes, *changes, a], 5)['test', 1]
        self.assertEqual((counts['hits'], counts['misses'], counts['denied_hits'],
                          counts['denied_misses']), (5, 5, 4, 4))
        with self.assertRaisesRegex(ValueError, 'cached answer differs'):
            replay([a, denied], 2)
        replacement = replace(denied, geometry_epoch=1)
        self.assertEqual(replay([a, replacement], 2)['test', 1]['denied_misses'], 1)
        for row in boundaries([a, replace(replacement, window=2)]):
            self.assertEqual((row['shared_keys'], row['contradictory_shared_keys']), (0, 0))
        for row in boundaries([a, *changes])[:4]:
            self.assertEqual(row['contradictory_shared_keys'], 1)

    def test_window_reset_and_lru_promotion(self):
        a = Check('test', 1, 1, 0, 7, 0, 0, 1, 8, 100)
        b = replace(a, node=8, target=9)
        c = replace(a, node=9, target=10)
        q = [a, b, a, c, replace(a, window=2), replace(b, window=2)]
        counts = replay(q, 2)
        self.assertEqual(counts['test', 1]['evictions'], 1)
        self.assertEqual((counts['test', 2]['hits'], counts['test', 2]['misses']), (1, 1))
        self.assertEqual(replay(q, 2, reset_window=True)['test', 2]['misses'], 2)
        self.assertEqual(replay(q, 0)['test', 1]['misses'], 4)

    def test_complete_archive(self):
        with ZipFile(ARCHIVE) as archive:
            generated = tables(archive)
            checks = streams(archive)['scalar']
        for name, rows in generated.items():
            self.assertEqual((ROOT/name).read_bytes(), as_csv(rows).encode())
        self.assertEqual(len(checks), 5485)
        self.assertEqual(len({q.net for q in checks}), 21)
        self.assertEqual(len({q.window for q in checks}), 24)
        counts = Counter(q.key() for q in checks)
        repeated, = (key for key, count in counts.items() if count > 1)
        occurrences = [(i, q.pop) for i, q in enumerate(checks) if q.key() == repeated]
        self.assertEqual((repeated, occurrences), ((178, 10100372, 5, 0), [(4827, 81), (4864, 218)]))
        first, last = (i for i, _ in occurrences)
        self.assertEqual(len({q.key() for q in checks[first+1:last]}), 36)
        denied, = (q for q in checks if not q.allowed)
        self.assertEqual(denied.record(), [4956, 223, 3313344, 1, 0, 0])
        self.assertIn(replace(denied, direction=0, allowed=1, target=denied.node+1), checks)
        expected = {
            ('scalar', 'negotiation'): (2330, 170, 0, 1),
            ('scalar', 'second chance'): (3155, 429, 1, 0),
            ('full', 'negotiation'): (1529, 130, 0, 1),
            ('full', 'second chance'): (1870, 259, 1, 0),
            ('ring', 'negotiation'): (513, 79, 0, 0),
            ('ring', 'second chance'): (561, 119, 0, 0),
        }
        summary = generated['seed_geometry_cache.csv']
        for scope in ('window', 'net-tagged'):
            for capacity in (36, 37):
                self.assertCountEqual(((r['stream'], r['phase']) for r in summary
                                       if r['scope'] == scope and r['capacity'] == capacity),
                                      list(expected))
        for row in summary:
            queries, terminal, possible, denied = expected[row['stream'], row['phase']]
            hits = possible if row['capacity'] >= 37 else 0
            self.assertEqual((row['queries'], row['terminal'], row['hits'], row['misses'],
                              row['terminal_hits'], row['denied_hits'], row['denied_misses']),
                             (queries, terminal, hits, queries-hits, 0, 0, denied))
        projections = {r['projection']: (r['shared_keys'], r['contradictory_shared_keys'])
                       for r in generated['seed_geometry_cache_boundaries.csv']}
        self.assertEqual(projections, {'drop net': (0, 0), 'drop layer': (624, 0),
                                      'drop direction': (1813, 1), 'drop kind': (0, 0),
                                      'reverse near': (0, 0), 'reverse terminal': (0, 0),
                                      'cross window': (0, 0)})
