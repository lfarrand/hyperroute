# SPDX-License-Identifier: AGPL-3.0-or-later
import struct
import unittest

from winner_lane import analyze, HIGH


class WinnerLaneTest(unittest.TestCase):
    def test_wrong_prediction_after_priority_decrease_and_lower_node_tie(self):
        # The starts in lanes 0 through 4 set a stride of +1. Before the next
        # selection an offer lowers node 6 to the same priority as node 37 in lane 5.
        key = lambda priority, node: (priority << 32) | node
        seeds = [key(i + 1, i) for i in range(5)] + [key(8, 37), key(20, 6)]
        better = key(8, 6)
        accepted = [*seeds[:5], better, seeds[5]]
        ops = seeds + [HIGH | n for n in seeds[:5]] + [better, HIGH | better, HIGH | seeds[5], HIGH | seeds[6]]
        stats = analyze(struct.pack(f"<{len(ops)}Q", *ops), (64, 1, 1),
                        iter([f"pop {HIGH | k}" for k in accepted] + ["end"]))
        self.assertEqual((stats["attempts"][3], stats["certified"][3]), (2, 1))
        self.assertEqual((stats["accepted"], stats["decreases"]), (7, 1))

    def test_empty_and_inconsistent_oracle(self):
        self.assertEqual(analyze(b"", (1, 1, 1), iter(["end"]))["attempts"], [0] * 5)
        with self.assertRaisesRegex(ValueError, "exact accepted key"):
            analyze(struct.pack("<QQ", 0, HIGH), (1, 1, 1), iter(["end"]))
