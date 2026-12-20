# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
import struct
import unittest
from zlib import crc32

from corner_batch_bound import as_csv
from seed_queue_codec import (
    U32, certified_prefix, original_section, pack_queue, seed_queue, study, truncate, unpack_from,
    unpack_queue,
)


def row(node, priority, offers=()):
    values = [node, priority, len(offers), 0, 0, 0, 0]
    for dest, order in offers:
        values.extend((dest, order, 0, node, 1, 0))
    return values


class SeedQueueCodecTest(unittest.TestCase):
    def test_word_extrema_duplicates_and_empty(self):
        for keys, floor in (((), None), ((), 0), ((0,), 0), ((5, 5), None),
                            ((0, U32, U32+1), (1 << 64)-1), ((0,)*256, 0)):
            with self.subTest(keys=keys, floor=floor):
                self.assertEqual(unpack_queue(pack_queue(keys, floor)), (keys, floor))
        self.assertEqual(unpack_queue(pack_queue((0, U32 << 32), None))[0], (0, U32 << 32))
        for keys, floor in (((5, 4), None), ((5,), 4), ((-1,), None), ((), 1 << 64), ((0,)*257, None)):
            with self.assertRaises(ValueError):
                pack_queue(keys, floor)

    def test_damaged_wire_and_noncanonical_records(self):
        data = pack_queue((1, 2, 3), 4)
        for i in range(len(data)):
            with self.assertRaises(ValueError):
                unpack_queue(data[:i] + bytes([data[i] ^ 1]) + data[i+1:])
        for cut in range(len(data)):
            with self.assertRaises(ValueError):
                unpack_queue(data[:cut])
        def frame(payload):
            return payload+struct.pack('<I', crc32(payload))
        def prefix(count, first):
            return struct.pack('<2sHQ', b'Q1', count, first)
        for payload in (
            b'Q0\0\0', struct.pack('<2sH', b'Q1', 257), b'Q1\1\0',
            prefix(2, 0)+b'\x80'*4, prefix(2, 0)+b'\x80\0\0\0',
            prefix(2, 0)+b'\0\1\0\0',  # Node underflow.
            prefix(2, U32 << 32)+b'\1\0\0\0',  # Priority overflow.
            prefix(0x8001, 2)+b'\0\1\0\0',  # Excluded combined key sorts first.
            prefix(2, 0)+b'\0\2\1\0', prefix(1, 0)+bytes(4),
        ):
            with self.subTest(payload=payload), self.assertRaises(ValueError):
                unpack_queue(frame(payload))

    def test_original_packet_bounds(self):
        header = bytearray(104)
        struct.pack_into('<III', header, 12, 2, 3, 4)
        self.assertEqual(seed_queue(header+original_section((0, 23), 23)), ((0, 23), 23))
        for section in (b'', original_section((24,), None), original_section((), 24),
                        struct.pack('<IIQ', 0, 2, 0), struct.pack('<IIQ', 0, 0, 1),
                        original_section((1,), None)[:-1], struct.pack('<IIQ', 257, 0, 0)):
            with self.assertRaises(ValueError):
                seed_queue(header+section)

    def test_floor_survives_section_boundaries(self):
        # The floor at zero is present even with no locally held keys. A
        # concatenated second queue checks that the decoder consumed exactly one.
        first = pack_queue((), 0)
        second = pack_queue((0,), None)
        stream = first + second
        keys, floor, end = unpack_from(stream)
        self.assertEqual((keys, floor, end), ((), 0, len(first)))
        self.assertEqual(unpack_from(stream[end:]), ((0,), None, len(second)))
        self.assertEqual(truncate((1, 2), 3, 256), ((1, 2), 3))
        self.assertEqual(truncate((1, 2), 3, 1), ((1,), 2))

    def test_external_order_ties_and_reopened_offers(self):
        base = 10 << 32
        k = tuple(base+n for n in (1, 3, 3, 5))
        self.assertEqual(truncate(k, base+5, 4), (k, base+5))
        self.assertEqual(truncate(k, base+5, 2), (k[:2], base+3))
        self.assertEqual(truncate(k, None, 0), ((), k[0]))
        with self.assertRaises(ValueError):
            truncate(k, None, -1)
        rows = [row(1, 10, [(2, 10)]), row(2, 10), row(3, 10)]
        self.assertEqual(certified_prefix(*truncate(k, None, 2), rows), 2)
        self.assertEqual(certified_prefix(*truncate(k, None, 3), rows), 3)
        self.assertEqual(certified_prefix((), 0, [row(0, 0)]), 0)
        self.assertEqual(certified_prefix((), None, []), 0)
        with self.assertRaisesRegex(ValueError, 'missing'):
            certified_prefix((), None, [row(0, 0)])
        with self.assertRaisesRegex(ValueError, 'minimum'):
            certified_prefix((1,), None, [row(2, 0)])
        # Two offers to the same node leave a stale pending key. A later
        # successful offer reopens that node, and its new key may decrease.
        rows = [row(1, 0, [(2, 1), (2, 2)]), row(2, 1), row(3, 3, [(2, 1)]), row(2, 1)]
        self.assertEqual(certified_prefix((1, (3 << 32)+3), None, rows), 4)
        # If the first stale key already reaches the floor, stop even if the
        # next eligible archived expansion would have a different priority.
        self.assertEqual(certified_prefix((1,), (2 << 32)+2, rows), 2)

    def test_offered_key_with_same_priority_as_external_minimum(self):
        # Seed 1 offers a key at the external priority. Only a smaller node ID
        # can retire before the floor, even if the offered key is locally held.
        floor = (1 << 32) + 4
        for dest, count in ((3, 2), (4, 1), (5, 1)):
            with self.subTest(dest=dest):
                rows = [row(1, 0, [(dest, 1)]), row(dest, 1)]
                self.assertEqual(certified_prefix((1,), floor, rows), count)

    def test_all_archived_queues_and_certificates(self):
        results = study()
        self.assertEqual(as_csv(results), Path(__file__).with_name('seed_queue_codec.csv').read_text())
        for arm, accepted, certified64, minima in (
            ('full', (3614, 3857), (3528, 3653), (76, 75)),
            ('ring', (498, 435), (479, 435), (76, 60)),
        ):
            for i, phase in enumerate(('negotiation', 'second chance')):
                by_phase = [r for r in results if r['phase'] == phase and r['arm'] == arm]
                entire = [r for r in by_phase if r['capacity'] == 256]
                self.assertEqual(len(entire), 12)
                self.assertEqual(sum(r['certified'] for r in entire), accepted[i])
                self.assertEqual(max(r['minimum_capacity'] for r in entire), minima[i])
                self.assertEqual(sum(r['certified'] for r in by_phase if r['capacity'] == 64), certified64[i])
                self.assertEqual(sum(r['packed_queue_bytes'] for r in entire), (4012, 6416)[i])
                self.assertTrue(all(r['packed_queue_bytes'] < r['original_queue_bytes'] for r in entire))

        indexed = {(r['window'], r['arm'], r['capacity']): r for r in results}
        for arm, accepted in (('full', 156), ('ring', 89)):
            short = indexed[13982, arm, 75]
            self.assertEqual(short['floor'], (3271622656 << 32) | 2853609)
            self.assertEqual((short['certified'], short['first_blocked_key']), (81, short['floor']))
            enough = indexed[13982, arm, 76]
            self.assertEqual((enough['floor'], enough['certified']), ('', accepted))
        second = indexed[20032, 'full', 74]
        self.assertEqual((second['certified'], second['first_blocked_key']), (324, second['floor']))
        self.assertEqual(indexed[20032, 'full', 75]['certified'], 480)
        for r in results:
            if r['capacity'] != 256:
                continue
            base = (r['window'], r['arm'])
            minimum = r['minimum_capacity']
            self.assertEqual(indexed[(*base, minimum)]['certified'], r['accepted'])
            self.assertLess(indexed[(*base, minimum - 1)]['certified'], r['accepted'])
            self.assertEqual(r['original_floor'] != '', r['window'] in (1811, 20198, 20271, 20830, 21004))
