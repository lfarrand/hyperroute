# SPDX-License-Identifier: AGPL-3.0-or-later
"""Unit tests for exact A* negotiation read-set comparison."""
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

import numpy as np

from seed_negotiation_readset import (
    build_exact_code_map,
    load_readsets,
    masked_cells_equal,
    verify_readset_inside_box,
)
from seed_negotiation_readset_verify import verify


class NegotiationReadsetTest(unittest.TestCase):
    def test_load_readsets_and_validation(self):
        with TemporaryDirectory() as tmp:
            p = Path(tmp) / 'readset.bin'
            payload = struct.pack('<III', 7, 3, 2) + struct.pack('<IQ', 1, 0b101) + struct.pack('<IQ', 5, 1 << 63)
            p.write_bytes(payload)
            rs = load_readsets(p, 1, 10)
            flags, tiles, masks = rs[7]
            self.assertEqual(flags, 3)
            self.assertEqual(tiles.tolist(), [1, 5])
            self.assertEqual(masks.tolist(), [5, 1 << 63])
            # Zero mask rejected
            p.write_bytes(struct.pack('<III', 7, 3, 1) + struct.pack('<IQ', 1, 0))
            with self.assertRaisesRegex(ValueError, 'zero cell mask'):
                load_readsets(p, 1, 10)
            # Trailing bytes rejected
            p.write_bytes(payload + b'\x00')
            with self.assertRaisesRegex(ValueError, 'trailing'):
                load_readsets(p, 1, 10)

    def test_verify_readset_inside_box(self):
        # Grid 16x16 (cols=2, rows=2), box x0=2..12, y0=2..12
        # Cell (dy=2, dx=2) in block (by=0, bx=0) is bit 2*8+2 = 18 -> inside!
        verify_readset_inside_box(np.array([0], dtype=np.uint32), np.array([1 << 18], dtype=np.uint64),
                                  2, 2, 2, 2, 12, 12)
        # Cell (dy=1, dx=2) is y=1 < y0=2 -> must raise!
        with self.assertRaisesRegex(ValueError, 'outside'):
            verify_readset_inside_box(np.array([0], dtype=np.uint32), np.array([1 << 10], dtype=np.uint64),
                                      2, 2, 2, 2, 12, 12)

    def test_masked_cells_and_exact_map(self):
        # 0: all zero
        # 1: count_[0,0] = 1, count_m_[0,0] = 1
        # 2: count_[0,0] = 0, count_m_[0,0] = 1 (margin-only!)
        # 3: count_[1,1] = 1, count_m_[1,1] = 1
        tiles = np.zeros((4, 2, 8, 8), dtype='<u2')
        tiles[1, 0, 0, 0] = 1
        tiles[1, 1, 0, 0] = 1
        tiles[2, 1, 0, 0] = 1
        tiles[3, 0, 1, 1] = 1
        tiles[3, 1, 1, 1] = 1

        ex_map, n_ex = build_exact_code_map(tiles)
        self.assertEqual(n_ex, 3)
        self.assertEqual(ex_map[0], ex_map[2])  # margin-only matches zero on count_
        self.assertNotEqual(ex_map[0], ex_map[1])

        # Mask reading ONLY cell (1,1) = bit 9 ignores difference at (0,0)
        ca = np.array([0], dtype=np.uint32)
        cb = np.array([1], dtype=np.uint32)
        self.assertTrue(masked_cells_equal(tiles, ca, cb, np.array([1 << 9], dtype=np.uint64), None))
        # Mask reading cell (0,0) = bit 0 detects difference at (0,0)
        self.assertFalse(masked_cells_equal(tiles, ca, cb, np.array([1 << 0], dtype=np.uint64), 0))
        # Margin-only diff at (0,0) ignored when map_index=0 (count_ only), detected when map_index=None or 1
        cc = np.array([2], dtype=np.uint32)
        self.assertTrue(masked_cells_equal(tiles, ca, cc, np.array([1 << 0], dtype=np.uint64), 0))
        self.assertFalse(masked_cells_equal(tiles, ca, cc, np.array([1 << 0], dtype=np.uint64), 1))
        self.assertFalse(masked_cells_equal(tiles, ca, cc, np.array([1 << 0], dtype=np.uint64), None))

    def test_corrupt_archive_rejected(self):
        with TemporaryDirectory() as tmp:
            bad = Path(tmp) / 'bad.zip'
            with ZipFile(bad, 'w') as z:
                z.writestr('archive-sha256.json', json.dumps({'readset.bin': '0' * 64}))
                z.writestr('readset.bin', b'corrupt')
            with self.assertRaisesRegex(ValueError, 'membership'):
                verify(bad)


if __name__ == '__main__':
    unittest.main()
