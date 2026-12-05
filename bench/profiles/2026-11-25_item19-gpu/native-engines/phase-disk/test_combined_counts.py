# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from combined_counts import checked_counts, target_totals


class CombinedCounts(unittest.TestCase):
    original = "cached via audit 10 3 2 1"
    report = {"phases": [{"phase": p} for p in ("negotiate 1", "second chance", "cleanup second chance")]}
    log = """hr_combined negotiate 1 4 2 0 0 0
hr_combined second chance 5 2 1 19 13
hr_combined cleanup second chance 1 1 0 7 3
cached via audit 6 2 1 1
cached via audit 4 1 1 0"""

    def test_keeps_phase_identity_and_checks_workers(self):
        groups = target_totals(checked_counts(self.log, self.report, self.original))
        self.assertEqual(groups["negotiation"]["via_sites"], 4)
        self.assertEqual(groups["second chance"]["track_flag_reads"], 19)

    def test_rejects_wrong_phase_or_original_counts(self):
        with self.assertRaisesRegex(ValueError, "sequence"):
            checked_counts(self.log.replace("cleanup second chance", "cleanup"), self.report, self.original)
        with self.assertRaisesRegex(ValueError, "original"):
            checked_counts(self.log, self.report, self.original.replace("10", "9"))
        with self.assertRaisesRegex(ValueError, "invalid"):
            checked_counts(self.log.replace("5 2 1 19", "5 2 3 19"), self.report, self.original)
