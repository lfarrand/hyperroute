# SPDX-License-Identifier: AGPL-3.0-or-later
import struct
import unittest

from lazy_state_check import offered_bits


class LazyStateTest(unittest.TestCase):
    def test_repeated_offers_pops_and_partial_bytes(self):
        ops = [1, 1, 8, (1 << 63) | 1, (1 << 63) | 3]
        self.assertEqual(offered_bits(struct.pack("<5Q", *ops), 9), b"\x02\x01")
        with self.assertRaisesRegex(ValueError, "outside window"):
            offered_bits(struct.pack("<Q", 9), 9)


class EqualPriorityGroupTest(unittest.TestCase):
    def test_new_and_reoffered_equal_priority_nodes_split_group(self):
        from priority_groups import groups
        high = 1 << 63
        a, b, c = (0x40000000 << 32) + 2, (0x40000000 << 32) + 4, (0x40000000 << 32) + 1
        words = [a, b, high | a, c, high | c, b, high | b, high | b]
        trace = [f"pop {high | k}" for k in (a, c, b)] + ["end"]
        row = groups(struct.pack("<8Q", *words), iter(trace), 8)
        self.assertEqual(row, dict(accepted=3, ready={1: 1, 2: 2}, prefix={1: 3}, prefix_when_32_ready={}))
        with self.assertRaisesRegex(ValueError, "accepted key"):
            groups(struct.pack("<8Q", *words), iter(["end"]), 8)

    def test_full_wave_ready_can_have_short_prefix(self):
        from priority_groups import groups
        high = 1 << 63
        base = 0x40000010 << 32
        original = [base + i for i in range(1, 33)]
        lower = base - (1 << 32)
        words = original + [high | original[0], lower, high | lower]
        trace = iter([f"pop {high | original[0]}", f"pop {high | lower}", "end"])
        row = groups(struct.pack("<35Q", *words), trace, 33)
        self.assertEqual(row["prefix_when_32_ready"], {1: 1})
