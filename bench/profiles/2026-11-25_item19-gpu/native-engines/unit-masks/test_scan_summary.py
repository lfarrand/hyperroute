# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from scan_summary import summarize


class TestScanSummary(unittest.TestCase):
    def setUp(self):
        self.reference = 'hr_square_demand 1 1 10 160 7 112 4 64 18 3'
        self.log = 'unit_mask_opportunity 7 4 3 1 0 1' + ' 0'*13

    def test_different_scan_lengths(self):
        result = summarize(self.log, self.reference)
        self.assertEqual(result['certified_scans'], 2)
        self.assertEqual(result['visits_in_certified_scans'], 4)
        self.assertEqual(result['original_visits'], 18)

    def test_mismatched_reference_and_impossible_histogram(self):
        for old, new in [('7 4', '7 3'), ('7 4 3', '7 4 2'), ('3 1 0 1', '3 4 0 1')]:
            with self.assertRaises(ValueError):
                summarize(self.log.replace(old, new), self.reference)
