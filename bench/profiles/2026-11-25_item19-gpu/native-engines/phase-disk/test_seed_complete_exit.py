# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
import struct
import unittest
from zipfile import ZipFile

from seed_complete_exit import (
    ROOT, decode_receipt, decode_rows, pack_path, probe_rows, receipt, replay, study, unpack_path, words,
)


def capture(window):
    with ZipFile(ROOT / 'm5-seed-edge-demand.zip') as z:
        stem = f'{window}-0'
        return (words(z.read(f'full/tiles-{stem}.bin')),
                decode_rows(words(z.read(f'scalar/patch-{stem}.oracle'))),
                probe_rows(z.read(f'scalar/patch-{stem}.probes')))


class CompleteExitTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.records = {r['window']: r for r in study()}

    def test_saved_csv_reopens(self):
        with (ROOT / 'seed_complete_exit.csv').open(newline='') as stream:
            self.assertEqual(list(csv.DictReader(stream)),
                             [{k: str(v) for k, v in r.items()} for r in self.records.values()])

    def test_empty_queue_and_counters(self):
        r = self.records[20316]
        self.assertEqual((r['exit'], r['device_stop'], r['device_rows'], r['pops']), ('empty', 6, 348, 348))
        self.assertEqual(r['seed_keys'] + r['offers'], r['pops'] + r['stale_pops'])
        self.assertEqual((r['pending_known'], r['via_offers'], r['unstaged_pops'], r['unstaged_offers']), (0, 0, 0, 0))
        self.assertEqual((r['via_checks'], r['illegal_memo_sites'], r['exact_checks'], r['edge_lookups'],
                          r['edge_misses'], r['met_edge'], r['path_nodes']), (321, 232, 2, 97, 0, 0, 0))
        self.assertEqual(r['frame_bytes'], 6 + 4 * 99)

    def test_successful_scalar_walks(self):
        self.assertEqual(set(self.records), {7971, 16982, 20316, 21004})
        for w, pops, prefix, count in [(7971, 758, 96, 96), (16982, 270, 92, 55), (21004, 260, 218, 87)]:
            with self.subTest(window=w):
                r = self.records[w]
                self.assertEqual((r['exit'], r['pops'], r['device_rows'], r['path_nodes']), ('goal', pops, prefix, count))
                self.assertEqual((r['device_stop'], r['selected_metal_path']), (1, 0))
                self.assertGreater(r['unstaged_pops'], 0)
                self.assertGreater(r['pending_known'], 0)
                self.assertEqual(r['frame_bytes'], 6 + 4*(r['exact_checks']+r['edge_lookups']) + 4 + count//2)

    def test_failure_needs_last_pop_and_all_seeds(self):
        packet, rows, probes = capture(20316)
        with self.assertRaisesRegex(ValueError, 'live keys'):
            replay(packet, rows[:-1], probes[:-1])
        packet = list(packet)
        packet[27:30] = [1, 0xffffffff, 0xffffffff]
        with self.assertRaisesRegex(ValueError, 'live keys'):
            replay(tuple(packet), rows, probes)

    def test_corrupt_order_and_parent(self):
        packet, rows, probes = capture(7971)
        bad = list(rows[0])
        bad[1] ^= 1
        with self.assertRaisesRegex(ValueError, 'ordered minimum'):
            replay(packet, [tuple(bad), *rows[1:]], probes)
        i = next(i for i, r in enumerate(rows) if r[2])
        bad = list(rows[i])
        bad[10] ^= 1
        rows[i] = tuple(bad)
        with self.assertRaisesRegex(ValueError, 'invalid offer'):
            replay(packet, rows, probes)

    def test_missing_via_check(self):
        packet, rows, probes = capture(20316)
        i = next(i for i, row in enumerate(rows) if row[4])
        row = list(rows[i])
        row[4] = 0
        rows[i] = tuple(row)
        with self.assertRaisesRegex(ValueError, 'via generation'):
            replay(packet, rows, probes)

    def test_receipt_preserves_border_path_and_request_kind(self):
        # E, via to layer 1, S. The final high nibble is padding.
        path = (4, 5, 14, 17)
        args = (4, 2, True, path, [(4, 0, 1), (14, 2, 0)])
        frame = receipt(*args, 3, 3)
        self.assertEqual(decode_receipt(frame, 3, 3), args)
        self.assertEqual(pack_path(path, 3, 3), struct.pack('<I', 4) + bytes((0x90, 0xf2)))
        args = (1, 0, False, (0,), [])
        self.assertEqual(decode_receipt(receipt(*args, 1, 1), 1, 1), args)

    def test_reject_bad_steps_and_frames(self):
        for path in [(2, 3), (3, 13), (36,)]:
            with self.subTest(path=path), self.assertRaises(ValueError):
                pack_path(path, 3, 3)
        src = struct.pack('<I', 0)
        for bad in [0x80, 0xff, 0xfc, 0xf4]:
            with self.subTest(step=bad), self.assertRaises(ValueError):
                unpack_path(src + bytes([bad]), 3, 3)
        for flags, fresh, req, suffix in [(0, 0, 0, b''), (1, 2, 0, b''), (1, 0, 1, b''),
                                          (32769, 0, 0, b''), (1, 0, 0, src), (1, 0, 1, b'\xff' * 4)]:
            with self.subTest(flags=flags, fresh=fresh, req=req), self.assertRaises(ValueError):
                decode_receipt(struct.pack('<HHH', flags, fresh, req) + suffix, 3, 3)


if __name__ == '__main__':
    unittest.main()
