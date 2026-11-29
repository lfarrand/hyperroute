# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from batch_span import analyze, batch_counts


class BatchSpanTest(unittest.TestCase):
    def test_chains_and_barriers(self):
        result = batch_counts([[1, 9, 2], [7, 1], []])
        self.assertEqual((result["pops"], result["asynchronous"], result["lockstep"]), (20, 12, 18))
        self.assertEqual(batch_counts([])["asynchronous"], 0)

    def test_batch_and_solo_with_same_net(self):
        lines = ["hr_batch_begin\tp\t2", "hr_member_begin\t1\t8", "hr_window_phase\tp\t1",
                 "hr_live_indexed 8 1 1 2 2 5 digest", "hr_member_end", "hr_member_begin\t0\t7",
                 "hr_window_phase\tp\t1", "hr_live_indexed 7 1 1 2 2 2 digest", "hr_member_end",
                 "hr_batch_end", "hr_window_phase\tp\t0", "hr_live_indexed 8 1 1 2 2 4 digest"]
        p = analyze(lines)["phases"]["p"]
        self.assertEqual((p["windows"], p["pops"], p["asynchronous"], p["lockstep"]), (3, 11, 9, 9))
        with self.assertRaisesRegex(ValueError, "incomplete"):
            analyze(lines[:4])
        with self.assertRaisesRegex(ValueError, "different net"):
            analyze([*lines[:3], lines[3].replace("indexed 8", "indexed 7")])
        with self.assertRaisesRegex(ValueError, "missing batch member"):
            analyze([*lines[:5], "hr_batch_end"])
