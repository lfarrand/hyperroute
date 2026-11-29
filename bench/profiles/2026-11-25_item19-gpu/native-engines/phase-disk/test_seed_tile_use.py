# SPDX-License-Identifier: AGPL-3.0-or-later
from collections import Counter
import unittest
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, words
from patch_frontier_evidence import decode_rows
from seed_tile_use import (
    address_score, edge_tile, planar_tiles, predicted_tiles, request_tiles, results, tile_id,
)


class SeedTileUseTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.runs, cls.addresses, cls.scores = results()

    def test_reproduces_three_tables(self):
        for name, rows in [('runs', self.runs), ('addresses', self.addresses),
                           ('scores', self.scores)]:
            self.assertEqual((ROOT / f'seed_tile_use_{name}.csv').read_bytes(), as_csv(rows).encode())
        self.assertEqual((len(self.runs), len(self.scores)), (96, 108))

    def test_tile_boundaries_layer_and_direction(self):
        grid = (10, 9, 2)
        self.assertEqual([tile_id(n, *grid) for n in [0, 7, 8, 79, 80, 89, 90, 179]],
                         [0, 0, 1, 1, 2, 3, 0, 3])
        self.assertEqual(request_tiles([(167,)], [0b00000111], grid), [(1, 3, 2)])
        for node, direction in [(9, 0), (80, 2), (0, 5), (90, 8)]:
            with self.assertRaises(ValueError):
                edge_tile(node, direction, grid)
        with self.assertRaises(ValueError):
            tile_id(180, *grid)
        for masks in ([], [-1], [256]):
            with self.assertRaises(ValueError):
                request_tiles([(0,)], masks, grid)

    def test_projected_planar_reads_and_first_missing_address(self):
        packet = [0] * 30
        packet[3:6] = [10, 9, 2]
        packet[8:12] = [7, 7, 9, 8]
        packet[23] = 2
        neighbours = planar_tiles([(77,), (167,)], packet)
        self.assertEqual(neighbours, [(1, 3, 2), ()])
        rows = [((0,), (), ()), ((0,), (1, 1), (1, 1)), ((0,), (), ())]
        score = address_score(rows, {0}, [*neighbours, ()])
        self.assertEqual((score['address_prefix'], score['capped_planar_prefix'],
                          score['pop_inside'], score['offer_total']), (1, 0, 3, 2))

    def test_clipped_direction_and_priority_ties(self):
        # Equal-priority copies of one point on another layer have one spatial vote.
        nx, ny = 80, 8
        keys = [(16, 1), (32, 1), (nx * ny + 16, 1), (8, 2)]
        self.assertEqual(predicted_tiles(nx, ny, keys, 5, 3), {1, 2, 4, 5, 6})
        self.assertEqual(predicted_tiles(9, 7, [(0, 1)], 81, 8), {0, 1})
        with self.assertRaisesRegex(ValueError, 'unordered'):
            predicted_tiles(nx, ny, keys[::-1], 3, 1)

    def test_all_proposal_and_committed_label_locations(self):
        """Build an independent histogram from every packet, preserving repeated writes."""
        actual = {(r['arm'], r['window'], r['tile']): r for r in self.addresses
                  if r['capture'] == 'edge'}
        with ZipFile(ROOT / 'm5-seed-edge-demand.zip') as archive:
            for entry in self.runs:
                if entry['capture'] != 'edge':
                    continue
                arm, w = entry['arm'], entry['window']
                stem = f'{arm}/tiles-{w}-0'
                nx, ny = words(archive.read(stem + '.bin'))[3:5]

                def tile(node):
                    y = node // nx % ny
                    return (y >> 3) * ((nx + 7) >> 3) + ((node % nx) >> 3)

                proposed = decode_rows(words(archive.read(stem + '.device'))[2:])
                scalar = decode_rows(words(archive.read(f'scalar/patch-{w}-0.oracle')))
                probes = probe_rows(archive.read(f'{arm}/probes-{w}-0.bin'))
                masks = words(archive.read(f'{arm}/requests-{w}.bin'))
                expected = Counter()
                for i, (row, trace, mask) in enumerate(zip(proposed, probes, masks, strict=True)):
                    outcome = 'suffix'
                    if i < entry['retired']:
                        self.assertEqual(row, scalar[i])
                        outcome = 'retired'
                    expected[tile(row[0]), outcome + '_pop'] += 1
                    for offer in range(row[2]):
                        expected[tile(row[7 + 6*offer]), outcome + '_offer'] += 1
                    for dest in trace:
                        expected[tile(dest), outcome + '_probe'] += 1
                    offsets = (1, nx+1, nx, nx-1, -1, -nx-1, -nx, 1-nx)
                    for d, delta in enumerate(offsets):
                        if mask & (1 << d):
                            expected[tile(row[0]+delta), outcome + '_edge_to'] += 1
                observed = Counter()
                for (a, window, loc), detail in actual.items():
                    if (a, window) == (arm, w):
                        for part in ('retired', 'suffix'):
                            for kind in ('pop', 'offer', 'probe', 'edge_to'):
                                col = part + '_' + kind
                                if detail[col]:
                                    observed[loc, col] = detail[col]
                self.assertEqual(expected, observed, (arm, w))

    def test_denial_and_unchecked_suffix(self):
        entry, = (r for r in self.runs if r['proposed'] > r['retired'])
        self.assertEqual((entry['window'], entry['arm'], entry['retired'], entry['proposed'],
                          entry['suffix_tiles'], entry['suffix_only_tiles']),
                         (4956, 'full', 222, 480, 17, 7))
        rows = [r for r in self.addresses if r['capture'] == 'edge' and
                r['window'] == entry['window'] and r['arm'] == entry['arm']]
        denied, = (r for r in rows if r['denied_edge_to'])
        self.assertEqual((denied['tile'], denied['denied_edge_to']), (52057, 1))
        self.assertEqual(sum(r['checked_edge_to'] - r['retired_edge_to'] for r in rows), 2)
        self.assertEqual(sum(r['suffix_edge_to'] for r in rows), 60)

    def test_phase_choice_is_winner_on_earlier_windows(self):
        for phase, reach, held_scores in [
                ('negotiation', 8, [480, 480, 480, 480, 270, 98]),
                ('second chance', 4, [480, 334, 361, 480, 67, 210])]:
            training = Counter()
            held = []
            for row in self.scores:
                if row['phase'] != phase:
                    continue
                self.assertEqual(row['split'], 'train' if row['stratum'] <= 6 else 'held')
                if row['policy'].startswith('ray-'):
                    candidate = int(row['policy'][4:])
                    if row['stratum'] <= 6:
                        training[candidate] += row['capped_address_prefix']
                    else:
                        held.append((candidate, row['capped_address_prefix']))
            self.assertEqual(max(sorted(training), key=training.get), reach)
            self.assertEqual(held, [(reach, score) for score in held_scores])


if __name__ == '__main__':
    unittest.main()
