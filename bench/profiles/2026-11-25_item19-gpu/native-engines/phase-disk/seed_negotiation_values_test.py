# SPDX-License-Identifier: AGPL-3.0-or-later
"""Unit tests for exact negotiation occupancy value comparison."""
import json
import struct
from tempfile import TemporaryDirectory
from pathlib import Path
import unittest
from zipfile import ZipFile

import numpy as np

from seed_negotiation_values import (
    border_cells_match,
    earliest_per_horizon,
    load_dictionary,
    load_values,
    verify_private_subtraction_identity,
)
from seed_negotiation_values_verify import verify


class NegotiationValuesTest(unittest.TestCase):
    def test_dictionary_uniqueness_and_zero_entry(self):
        with TemporaryDirectory() as tmp:
            p = Path(tmp) / 'dictionary.bin'
            t0 = np.zeros((2, 8, 8), dtype='<u2')
            t1 = t0.copy()
            t1[0, 1, 2] = 1
            p.write_bytes(t0.tobytes() + t1.tobytes())
            tiles = load_dictionary(p)
            self.assertEqual(tiles.shape, (2, 2, 8, 8))
            # Duplicate entry must be rejected.
            p.write_bytes(t0.tobytes() + t1.tobytes() + t1.tobytes())
            with self.assertRaisesRegex(ValueError, 'duplicate'):
                load_dictionary(p)
            # Non-zero entry 0 must be rejected.
            p.write_bytes(t1.tobytes())
            with self.assertRaisesRegex(ValueError, 'zeros'):
                load_dictionary(p)

    def test_values_parser_rejects_truncation_and_bad_order(self):
        with TemporaryDirectory() as tmp:
            p = Path(tmp) / 'values.bin'
            # Epoch 1, 2 blocks (block 1 then block 5)
            payload = struct.pack('<II', 1, 2) + struct.pack('<IIIII', 1, 0, 1, 0, 0) + struct.pack('<IIIII', 5, 1, 0, 0, 0)
            p.write_bytes(payload)
            epochs = load_values(p, 1, 10, 2)
            self.assertEqual(epochs[1][:, 0].tolist(), [1, 5])
            # Trailing bytes rejected
            p.write_bytes(payload + b'\x00')
            with self.assertRaisesRegex(ValueError, 'trailing'):
                load_values(p, 1, 10, 2)
            # Out-of-order block rejected
            bad = struct.pack('<II', 1, 2) + struct.pack('<IIIII', 5, 0, 0, 0, 0) + struct.pack('<IIIII', 1, 0, 0, 0, 0)
            p.write_bytes(bad)
            with self.assertRaisesRegex(ValueError, 'block order'):
                load_values(p, 1, 10, 2)

    def test_border_cell_vs_interior_and_blk_nz(self):
        # Build 4 dictionary tiles:
        # 0: all zero
        # 1: cell (y=0, x=0) has exact=1, margin=1 (outside clipped box x0=2, y0=2)
        # 2: cell (y=3, x=3) has exact=1, margin=1 (inside clipped box [2..12, 2..12])
        # 3: cells (0,0) and (3,3) both exact=1, margin=1
        tiles = np.zeros((4, 2, 8, 8), dtype='<u2')
        tiles[1, :, 0, 0] = 1
        tiles[2, :, 3, 3] = 1
        tiles[3, :, 0, 0] = 1
        tiles[3, :, 3, 3] = 1

        # 2x2 tiles covering [bx=0..1, by=0..1], clipped box [x0=2..12, y0=2..12]
        code_a = np.zeros((4, 2, 2), dtype=np.uint32)
        code_b = np.zeros((4, 2, 2), dtype=np.uint32)
        # Difference only at (0,0) on perimeter tile (by=0, bx=0) -> cells inside [2..12] match,
        # but blk_nz_ changes from 0 to 1!
        code_b[0, 0, 0] = 1
        diff = code_a != code_b
        self.assertTrue(border_cells_match(tiles, code_a, code_b, 0, 0, 1, 1, 2, 2, 12, 12, diff, check_blk_nz=False))
        self.assertFalse(border_cells_match(tiles, code_a, code_b, 0, 0, 1, 1, 2, 2, 12, 12, diff, check_blk_nz=True))

        # If another layer already had (0,0) occupied in BOTH a and b, blk_nz_ stays 1 in both!
        code_a[1, 0, 0] = 1
        code_b[1, 0, 0] = 1
        diff = code_a != code_b
        self.assertTrue(border_cells_match(tiles, code_a, code_b, 0, 0, 1, 1, 2, 2, 12, 12, diff, check_blk_nz=True))

        # Difference inside [2..12, 2..12] at cell (3,3) must fail even with check_blk_nz=False!
        code_b[0, 0, 0] = 2
        diff = code_a != code_b
        self.assertFalse(border_cells_match(tiles, code_a, code_b, 0, 0, 1, 1, 2, 2, 12, 12, diff, check_blk_nz=False))

        # Interior tile (by=1, bx=1) in a 3x3 box [bx=0..2, by=0..2] with x0=2..20, y0=2..20 is fully covered.
        ca3 = np.zeros((4, 3, 3), dtype=np.uint32)
        cb3 = np.zeros((4, 3, 3), dtype=np.uint32)
        cb3[0, 1, 1] = 1
        self.assertFalse(border_cells_match(tiles, ca3, cb3, 0, 0, 2, 2, 2, 2, 20, 20, ca3 != cb3, check_blk_nz=False))

    def test_private_subtraction_identity_and_underflow(self):
        tiles = np.zeros((4, 2, 8, 8), dtype='<u2')
        tiles[1, :, 0, 0] = 1  # net A
        tiles[2, :, 0, 0] = 2  # net A + net B
        tiles[3, :, 0, 0] = 1  # net B only (at different cell? make (1,1) = 1)
        tiles[3, :, 0, 0] = 0
        tiles[3, :, 1, 1] = 1

        # pre_src == pre_cur == [2], post_cur == [1] (ripped net A, delta = 1)
        verify_private_subtraction_identity(tiles, np.array([2, 0, 0, 0]), np.array([2, 0, 0, 0]), np.array([1, 0, 0, 0]))
        # pre_src == [1], pre_cur == [2], post_cur == [1] -> delta=1, priv=0 != post_cur=1 (also pre_src != pre_cur)
        verify_private_subtraction_identity(tiles, np.array([1, 0, 0, 0]), np.array([2, 0, 0, 0]), np.array([1, 0, 0, 0]))
        # Underflow if pre_src == [0] while delta = 1
        with self.assertRaisesRegex(ValueError, 'underflow'):
            verify_private_subtraction_identity(tiles, np.array([0, 0, 0, 0]), np.array([2, 0, 0, 0]), np.array([1, 0, 0, 0]))

    def test_non_monotonic_earliest_per_horizon(self):
        # Batch 5: valid at batch 1, INVALID at batch 2..3, valid at batch 4
        mask = np.array([False, True, False, False, True])
        ep = earliest_per_horizon(mask, 5)
        self.assertEqual(ep[1], 4)
        self.assertEqual(ep[2], 4)
        self.assertEqual(ep[4], 1)
        self.assertEqual(ep[8], 1)
        self.assertEqual(ep[14], 1)
        self.assertEqual(ep['pass'], 1)

    def test_corrupt_archive_is_rejected(self):
        with TemporaryDirectory() as tmp:
            bad = Path(tmp) / 'bad.zip'
            with ZipFile(bad, 'w') as z:
                z.writestr('archive-sha256.json', json.dumps({'snapshot.tsv': '0' * 64}))
                z.writestr('snapshot.tsv', b'corrupt')
            with self.assertRaisesRegex(ValueError, 'membership'):
                verify(bad)


if __name__ == '__main__':
    unittest.main()
