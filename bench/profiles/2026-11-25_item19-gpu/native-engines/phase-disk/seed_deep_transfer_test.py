# SPDX-License-Identifier: AGPL-3.0-or-later
from collections import Counter
import unittest
from zipfile import ZipFile

from corner_batch_bound import as_csv
from radeon_upload_evidence import study as replay_uploads
from seed_deep_transfer import ROOT, U24, U32, compact_labels, restore_labels, study, valid_event


class DeepTransfer(unittest.TestCase):
    def test_little_endian_label_and_null_parent(self):
        rows = [(0x010203, 0x7faabbcc, U32, U32, 0xff008877),
                (U24-1, 0x80000000, U24-1, U32, 0)]
        wire = compact_labels(rows, U32, U24)
        self.assertEqual(wire[:14], bytes.fromhex('03 02 01 cc bb aa 7f ff ff ff 77 88 00 ff'))
        self.assertEqual(len(wire), 28)
        self.assertEqual(list(restore_labels(wire, U32, U24)), rows)

    def test_generation_board_and_parent_bounds(self):
        for generation, nodes in [(0, 1), (U32+1, 1), (1, 0), (1, U24+1)]:
            with self.assertRaises(ValueError):
                compact_labels([], generation, nodes)
            with self.assertRaises(ValueError):
                list(restore_labels(b'', generation, nodes))
        for node, parent, seen in [(2, 0, 1), (0, 2, 1), (0, U24, 1), (0, U32, 2)]:
            with self.assertRaises(ValueError):
                compact_labels([(node, 0, parent, seen, 0)], 1, 2)
        for node, parent in [(1, 0), (0, 1)]:
            wire = compact_labels([(node, 0, parent, 1, 0)], 1, 2)
            with self.assertRaises(ValueError):
                list(restore_labels(wire, 1, 1))
            with self.assertRaises(ValueError):
                list(restore_labels(wire[:-1], 1, 2))

    def test_event_limits(self):
        row = dict(h2d_event_ns=4, decode_event_ns=2, submit_through_sync_ns=6, pinned_upload_bytes=8)
        self.assertTrue(valid_event(row, 2))
        for k, v in [('h2d_event_ns', 0), ('decode_event_ns', -1), ('submit_through_sync_ns', 5),
                     ('pinned_upload_bytes', 9), ('pinned_upload_bytes', 0)]:
            self.assertFalse(valid_event({**row, k: v}, 2), k)

    def test_original_hip_events_and_payloads(self):
        with ZipFile(ROOT/'studypc-border-decode.zip') as z:
            rows = replay_uploads(z.read)
            self.assertEqual(len(rows), 24)
            self.assertEqual(as_csv(rows).encode(), z.read('entries.csv'))

    def test_reproduce_frozen_csvs_and_budget(self):
        windows, samples, costs = study()
        for suffix, rows in [('_windows', windows), ('_samples', samples), ('', costs)]:
            self.assertEqual(as_csv(rows).encode(), (ROOT/f'seed_deep_transfer{suffix}.csv').read_bytes())
        self.assertEqual(len(set(w['ordinal'] for w in windows)), 6866)
        self.assertEqual(Counter(w['family'] for w in windows),
                         {'negotiation': 6276, 'second chance': 222, 'endgame': 144, 'cleanup': 224})
        for w in windows:
            known = w['family'] in ('negotiation', 'second chance')
            self.assertEqual(w['sparse_B'] is not None, known)
            self.assertEqual(w['compact_B'] is not None, known)
            if known:
                self.assertEqual(w['sparse_B'] - w['compact_B'], 6*w['seen'] - 16)
        self.assertEqual([(s['ordinal'], s['decode_event_ns']) for s in samples if not s['usable_event']],
                         [(980, -40960), (20068, -10180)])
        self.assertEqual(sum(r['sampled_seen'] for r in samples), 151088)
        self.assertEqual(len(costs), 18)
        whole = [r for r in costs if r['scope'] == 'whole']
        for r in whole:
            self.assertEqual((r['checkpointed'], r['known_sparse_B'], r['known_compact_B']),
                             (6498, 3208062214, 2466738550))
            self.assertAlmostEqual(r['us_per_start_20x']*6866/1e6,
                                   r['all_cost_s'] - r['exclusive_suffix_s']/20)
            self.assertLess(r['slack_20x_after_known_sparse_s'], 0)
        self.assertEqual({(r['trial'], r['engine']) for r in whole if r['slack_20x_after_known_compact_s'] > 0},
                         {(3, 'hip'), (3, 'cpu')})


if __name__ == '__main__':
    unittest.main()
