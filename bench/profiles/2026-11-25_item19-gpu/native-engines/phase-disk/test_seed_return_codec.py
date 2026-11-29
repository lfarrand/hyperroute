# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from unittest.mock import patch
from zipfile import ZipFile

from seed_return_codec import ROOT, SPARSE, as_csv, decode, encode, pack, study, words


class SeedReturnTest(unittest.TestCase):
    grid = (2, 7, 0, 3, 3, 4, 0, 17)

    def test_known_wire_with_probe_without_offer_and_literal_bits(self):
        # East and layer 2 were probed. Only the via produced an offer. Its
        # priority equals the pop, its cost is -0 bits and flags fit prediction.
        original = (pack([1, 2, 4, 19, 1, 1, 0, 17, 0xffffffff,
                          22, 19, 0x80000000, 4, 17, 8]), pack([2, 5, 22]), pack([0x82]))
        ctl = 1 | 1 << 10 | 1 << 22 | 1 << 24
        expected = [
            pack([1, 2, 8, 4, 19, ctl, 17, 0xffffffff, 19, 0x80000000, 8, 0x82]),
            pack([1, 2, SPARSE|6, 4, 19, ctl | 2 << 26, 17, 0xffffffff, 0x80000000, 0x82]),
        ]
        for sparse, packet in enumerate(expected):
            self.assertEqual(encode(*original, self.grid, sparse=sparse), packet)
            self.assertEqual(decode(packet, self.grid), original)

    def test_all_eleven_offers_are_literals(self):
        dests = [5, 8, 7, 6, 3, 0, 1, 2, 13, 22, 31]
        row = [1, 6, 4, 0xffffffab, 11, 1, 1, 0x80000000, 0x7fc12345]
        for i, dest in enumerate(dests):
            row.extend((dest, 1000+i, 0x7fc12345+i, 4, 17, 0xff000000+(i<<8)))
        original = pack(row), pack([11, *dests]), pack([255])
        length, sparse = (encode(*original, self.grid, sparse=s) for s in (False, True))
        self.assertEqual((len(length), len(sparse)), (12+156, 12+160))
        self.assertEqual(words(sparse)[8], (1 << 27)-1)
        self.assertEqual(decode(length, self.grid), original)
        self.assertEqual(decode(sparse, self.grid), original)

    def test_corrupt_headers_masks_directories_and_trailing_literals(self):
        ctl = 1 | 1 << 12
        base = [1, 0, SPARSE|5, 4, 10, ctl, 7, 8, 0]
        self.assertEqual(len(words(decode(pack(base), self.grid)[0])), 15)
        for at, value in [(0, 2), (1, 7), (2, SPARSE|7), (3, 36), (5, ctl | 1 << 29),
                          (5, ctl | 1 << 26), (5, 1 << 12), (5, 1 << 8), (8, 256)]:
            damaged = base.copy()
            damaged[at] = value
            with self.subTest(at=at, value=value), self.assertRaises(ValueError):
                decode(pack(damaged), self.grid)
        with self.assertRaisesRegex(ValueError, 'missing sparse directory'):
            decode(pack([1, 0, SPARSE|5, 4, 10, 7 | 7 << 12, 7, 8, 0]), self.grid)
        with self.assertRaisesRegex(ValueError, 'surplus'):
            decode(pack([0, 0, 1, 2]), self.grid)
        with self.assertRaisesRegex(ValueError, 'unaligned'):
            decode(b'x', self.grid)
        for sparse in (False, True):
            empty = pack([0, 2]), b'', b''
            self.assertEqual(decode(encode(*empty, self.grid, sparse=sparse), self.grid), empty)

    def test_denied_direction_and_retirement_are_independently_checked(self):
        with ZipFile(ROOT/'m5-seed-edge-demand.zip') as archive:
            read = archive.read
            masks = list(words(read('full/requests-4956.bin')))
            # The second direction requested on pop 223 was denied.
            masks[222] &= ~(1 << 1)
            entries = read('entries.csv')
            wrong_cut = entries.replace(b'4956,full,480,222,258,', b'4956,full,480,221,259,')
            self.assertNotEqual(wrong_cut, entries)
            for name, bad, message in (
                ('entries.csv', wrong_cut, 'retirement summary'),
                ('full/requests-4956.bin', pack(masks), 'requested edge|missing denial'),
            ):
                with self.subTest(source=name), patch.object(
                    archive, 'read', side_effect=lambda path: bad if path == name else read(path)
                ), self.assertRaisesRegex(ValueError, message):
                    study(archive)

    def test_speculative_suffix_writes_are_checked_for_each_codec(self):
        # Damage only the last memo in the unretired suffix after encoding.
        # Both decoders must expose the changed bytes to the archive comparison.
        with ZipFile(ROOT/'m5-seed-edge-demand.zip') as archive:
            expected = words(archive.read('full/tiles-4956-0.device'))
            for damage_sparse in (False, True):
                def damaged(device, probes, requests, grid, *, sparse=False):
                    if grid[1] == 4956 and words(device) == expected and sparse == damage_sparse:
                        data = list(expected)
                        pos = 2
                        for _ in range(data[0] - 1):
                            pos += 7 + 6*data[pos+2]
                        data[pos+6] ^= 1
                        device = pack(data)
                    return encode(device, probes, requests, grid, sparse=sparse)

                with self.subTest(sparse=damage_sparse), patch(
                    'seed_return_codec.encode', side_effect=damaged
                ), self.assertRaisesRegex(ValueError, 'differs|differ'):
                    study(archive)

    def test_archived_proposals_including_denied_suffix(self):
        with ZipFile(ROOT/'m5-seed-edge-demand.zip') as archive:
            rows = study(archive)
        self.assertEqual(as_csv(rows), (ROOT/'seed_return_codec.csv').read_text())
        self.assertEqual(len(rows), 48)
        self.assertEqual(sum(r['round_tripped_rows'] for r in rows), 8662)
        cut, = [r for r in rows if r['rejected']]
        self.assertEqual([cut[k] for k in ('window', 'retired', 'rejected', 'rejected_offers',
                                           'length_rejected_bytes', 'sparse_rejected_bytes')],
                         [4956, 222, 258, 1058, 18888, 13840])
        for r in rows:
            self.assertEqual(r['input_bytes'], sum(r[k] for k in (
                'input_header_bytes', 'input_tile_id_bytes', 'input_halo_flag_bytes',
                'input_field_ref_bytes', 'input_bound_directory_bytes', 'input_other_bytes')))
            base = r['return_header_bytes'] + r['row_header_bytes'] + r['request_bytes']
            self.assertEqual(r['length_bytes'], base + 12*r['offers'])
            self.assertEqual(r['sparse_bytes'], base + r['sparse_extra_directory_bytes'] +
                             4*(r['key_literals'] + r['cost_literals'] + r['field_literals']))


if __name__ == '__main__':
    unittest.main()
