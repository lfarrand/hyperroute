# SPDX-License-Identifier: AGPL-3.0-or-later
import struct
import unittest
from zipfile import ZipFile

import seed_combined_wire as wire


class CombinedWireTest(unittest.TestCase):
    def test_ledger(self):
        with (wire.ROOT/'seed_combined_wire.csv').open() as f:
            self.assertEqual(wire.as_csv(wire.study()), f.read())
        rows = wire.study()
        self.assertEqual(len(rows), 48)
        self.assertEqual(sum(r['rejected'] for r in rows), 258)
        self.assertEqual(sum(r['rejected_offers'] for r in rows), 1058)

    def test_input_retry(self):
        with ZipFile(wire.ROOT/'m5-seed-edge-demand.zip') as z:
            first = z.read('full/wire-1811-0.bin')
            second = z.read('full/wire-3393-0.bin')
        host = wire.fields.Bank('content', wire.SLOTS)
        recv = wire.fields.Bank('content', wire.SLOTS)
        first_packet = wire.encode_input(first, host)[0]
        second_packet = wire.encode_input(second, host)[0]
        self.assertEqual(wire.decode_input(first_packet, recv), first)
        offset = wire.QUEUE_AT
        for broken in [second_packet[:offset+3], second_packet[:-4], second_packet+b'\0'*4,
                       second_packet[:offset]+b'XX'+second_packet[offset+2:], first_packet]:
            with self.assertRaises(ValueError):
                wire.decode_input(broken, recv)
            self.assertEqual(recv.epoch[0], 1811)
        self.assertEqual(wire.decode_input(second_packet, recv), second)

    def test_return_extents(self):
        grid = (0, 0, 0, 2, 2, 4, 0, 1)
        sparse = wire.rows.SPARSE
        def packet(*words):
            return struct.pack(f'<{len(words)}I', *words)
        good = packet(1, 0, sparse|5, 0, 0, 0, 1, 2, 255)
        self.assertEqual(wire.decode_return(good, grid)[2], packet(255))
        for bad in (good[:-1], good[:-4], good+b'\0'*4, good[:-1]+b'\1',
                    packet(0, 0, 0), packet(481, 0, sparse), packet(0, 7, sparse),
                    packet(1, 0, sparse|5, 0, 0, 1<<26, 1, 2, 0)):
            with self.assertRaises(ValueError):
                wire.decode_return(bad, grid)
