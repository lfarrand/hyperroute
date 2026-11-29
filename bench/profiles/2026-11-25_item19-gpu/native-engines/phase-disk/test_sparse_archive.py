# SPDX-License-Identifier: AGPL-3.0-or-later
import struct
import unittest

from sparse_archive import ROWS, decode, encode
from sparse_pair import rebuild, spans


class SparseArchive(unittest.TestCase):
    def test_partial_block_and_incomplete_row(self):
        raw = bytes(range(256)) * (ROWS // 32) + b"abcdefgh"
        self.assertEqual(decode(encode(raw, 8), 8), raw)
        with self.assertRaisesRegex(ValueError, "incomplete row"):
            encode(raw[:-1], 8)
        with self.assertRaisesRegex(ValueError, "invalid column lengths"):
            decode(encode(b"123", 1), 4)

    def test_reordered_pair_and_page_renumbering(self):
        base = struct.pack("<8I", 64, 0, 65, 1, 0, 64, 129, 129)
        labels = bytes(range(64))
        actual = struct.pack("<6I", 129, 1, 64, 64, 65, 65)
        runs = list(spans(130, base, actual))
        self.assertEqual(runs, [(3, 1), (0, 2)])
        encoded = b"".join(struct.pack("<II", *r) for r in runs)
        self.assertEqual(rebuild(base, labels, encoded), (actual, labels[48:] + labels[:32]))
        with self.assertRaisesRegex(ValueError, "absent"):
            list(spans(130, base, struct.pack("<II", 66, 2)))
        with self.assertRaisesRegex(ValueError, "invalid span"):
            rebuild(base, labels, struct.pack("<II", 3, 2))
