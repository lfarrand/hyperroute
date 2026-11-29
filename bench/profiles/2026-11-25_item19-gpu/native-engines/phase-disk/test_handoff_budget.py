# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from handoff_budget import predict_at_entry, queue_policy, reconcile


class FrontierHandoff(unittest.TestCase):
    entry = "hr_frontier_handoff 1 4 3 1 5 2"
    short = "hr_live_indexed 7 0 0 2 0 8192 " + "00"*32
    long = "hr_live_indexed 7 0 0 2 0 8193 " + "aa"*32

    def check(self, lines):
        return reconcile(lines, [("negotiate 1", self.short), ("second chance", self.long)], 3, 2, 4)

    def test_current_key_and_unseen_flags_both_count(self):
        row, = self.check([self.short, self.entry, self.long])
        self.assertEqual((row["sparse_bytes"],row["dense_bytes"],row["remaining_pops"]), (113,240,1))

    def test_reject_missing_duplicate_wrong_key_window_and_bad_digest(self):
        for lines in ([self.short,self.long], [self.short,self.entry,self.entry,self.long],
                      [self.short,self.entry[:-1]+"4",self.long], [self.short,self.entry,self.long[:-1]+"0"]):
            with self.subTest(lines=lines), self.assertRaises(ValueError):
                self.check(lines)

    def test_entry_prediction_uses_only_last_completed_match_and_is_phase_specific(self):
        reference = [("negotiate 1", self.long), ("negotiate 2", self.long),
                     ("negotiate 2", self.short), ("negotiate 3", self.long), ("second chance", self.long)]
        checkpoints = [dict(ordinal=i, sparse_bytes=100+i) for i in (0,1,3,4)]
        predicted = predict_at_entry(reference, checkpoints)
        self.assertEqual(predicted["negotiation"], dict(early_starts=2, correct_long=1, short_starts=1,
                         late_starts=2, avoided_midsearch_bytes=101, short_pops=8192))
        self.assertEqual(predicted["second chance"]["early_starts"], 0)

    def test_queue_threshold_fixed_on_training_nets(self):
        rows = [dict(phase=p, net=n, pending=k, remaining_pops=v, sparse_bytes=100)
                for p in ("negotiate 3", "second chance") for n,k,v in ((2,1,1),(2,8,9),(1,2,10))]
        for phase in queue_policy(rows).values():
            self.assertEqual(phase["threshold"],8)
            self.assertEqual(phase["even_training"]["selected"]["remaining_pops"],9)
            self.assertEqual(phase["odd_holdout"]["selected"]["windows"],0)
