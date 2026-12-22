# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from activation_stages import observed, split_clock


class ActivationStages(unittest.TestCase):
    def test_split_boundary_and_unidentifiable_time(self):
        windows = [dict(count=10000, adaptive=1)]
        lines = ["hr_activation 0 8192 0 1 300", "hr_activation 0 8193 1 1 16", "hr_live_indexed end"]
        calls, = observed(lines, windows)
        self.assertEqual(split_clock(calls, 901, 101), dict(block_only=800, fine_only=101, mixed=0))
        self.assertEqual(split_clock(calls+[(8200, 0, 0, 0)], 901, 101)["mixed"], 101)
        with self.assertRaisesRegex(ValueError, "without a matching"):
            split_clock(calls[:1], 901, 101)
        with self.assertRaisesRegex(ValueError, "activation or window"):
            observed(lines[1::-1] + lines[2:], windows)
