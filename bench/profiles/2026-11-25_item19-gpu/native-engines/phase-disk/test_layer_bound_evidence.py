# SPDX-License-Identifier: AGPL-3.0-or-later
import json
import unittest
from zipfile import ZipFile

from corner_batch_bound import as_csv
from layer_bound_evidence import ROOT, encode, metal_replay, routed


class LayerBoundsTest(unittest.TestCase):
    def test_checked_route_and_gpu_queries(self):
        with ZipFile(ROOT / 'm5-layer-bound-exceptions.zip') as archive:
            self.assertEqual(as_csv(routed(archive.read)), archive.read('routes.csv').decode())
            results = metal_replay(archive.read)
            self.assertEqual(as_csv(results), archive.read('metal.csv').decode())
            self.assertEqual(len(results), 48)
            self.assertEqual(sum(r['compressed'] for r in results if r['phase'] == 'second chance'), 35)
            trial = json.loads(archive.read('trial.json'))
            self.assertEqual(trial['combined_s'], trial['negotiation_s'] + trial['second_chance_s'])

    def test_literal_fallback_and_slot_order(self):
        header = [0]*16
        header[8:11] = [1, 4, 1]
        literals = list(range(16))
        self.assertEqual(encode(header + [0] + literals), header + literals)
        with self.assertRaisesRegex(ValueError, 'slot'):
            encode(header + [1] + literals)
        with self.assertRaisesRegex(ValueError, 'missing'):
            encode(header + [0] + literals[:-1])
        header[10] = 0
        with self.assertRaisesRegex(ValueError, 'inactive'):
            encode(header + [1])
