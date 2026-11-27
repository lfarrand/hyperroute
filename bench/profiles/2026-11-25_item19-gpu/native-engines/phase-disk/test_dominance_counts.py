# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from dominance_counts import check_video


class ViaBounds(unittest.TestCase):
    report = {"phases": [{"phase": "negotiate 1"}]}
    old = [{"phase": "negotiate 1", "via_sites": 8, "rejected_sites": 4, "rejected_with_destination": 2}]

    def test_overlapping_predictions_account_for_three_other_layers(self):
        row, = check_video("hr_via_dominance negotiate 1 8 3 2 1 4 2 12 6 5", self.report, self.old)
        self.assertEqual(row["either"], 4)

    def test_two_layer_board_checks_one_other_layer(self):
        log = "hr_via_dominance negotiate 1 8 3 2 1 4 2 4 6 5"
        self.assertEqual(check_video(log, self.report, self.old, layers=2)[0]["destination_layers"], 4)
        with self.assertRaises(ValueError):
            check_video(log, self.report, self.old)
        with self.assertRaises(ValueError):
            check_video(log, self.report, self.old, layers=0)

    def test_rejects_impossible_counts_or_missing_phase(self):
        for counts in ("8 3 2 1 5 2 15 6 5", "8 3 2 1 4 3 12 6 5", "8 3 2 1 4 2 10 6 5"):
            with self.subTest(counts=counts), self.assertRaises(ValueError):
                check_video("hr_via_dominance negotiate 1 " + counts, self.report, self.old)
        with self.assertRaises(ValueError):
            check_video("", self.report, self.old)
