# SPDX-License-Identifier: AGPL-3.0-or-later
import struct
import unittest

from graph_read_counts import counts, poison_unread


class GraphReadCounts(unittest.TestCase):
    def test_source_and_destination_share_one_flag_word(self):
        row = counts([31, 8, 2, 0], {0}, {0, 2})
        self.assertEqual((row["flag_words"], row["distinct_words"], row["any_field"]), (2, 6, 3))
        for masks, popped, seeds in [([0], {0}, set()), ([0], set(), {0}),
                                     ([16], set(), set()), ([32], set(), set())]:
            with self.assertRaises(ValueError):
                counts(masks, popped, seeds)

    def test_poison_preserves_destination_passability_and_untouched_trailer(self):
        graph = b"head" + struct.pack("<8I", 513, 2, 3, 4, 512, 5, 6, 7) + b"tail"
        data = poison_unread(graph, 4, [8 | 16, 1 | 4])
        self.assertEqual((data[:4], data[-4:]), (b"head", b"tail"))
        self.assertEqual(struct.unpack_from("<8I", data, 4), (
            513 ^ (0xffffffff ^ 512), 0x7fc00000, 0x7fc00000, 4, 512, 0x7fc00000, 6, 0x7fc00000))
