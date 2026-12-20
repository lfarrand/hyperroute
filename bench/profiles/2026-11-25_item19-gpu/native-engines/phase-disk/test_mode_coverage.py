# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from mode_coverage import checked_windows, summarize


class WindowModes(unittest.TestCase):
    def test_history_uses_only_prior_windows_in_same_phase_family(self):
        refs = []
        log = []
        for phase, fixed in [("negotiate 1", True), ("negotiate 2", True), ("second chance", False)]:
            trace = "hr_live_indexed 7 0 0 99 99 8193 digest"
            refs.append((phase, trace))
            stages = "8193 0 0 0 1 0 0 0" if fixed else "8192 1 0 0 0 1 0 0"
            log.extend([f"hr_window_mode\t{phase}\t4 1 0 0 0 0 1 0 {int(not fixed)} {stages}", trace])
        rows = list(checked_windows(log, refs))
        self.assertEqual([r["predicted"] for r in rows], [False, True, False])
        groups = summarize(rows)
        self.assertEqual(groups["negotiation"]["coverage"]["predicted_fixed_in_live_bands"]["fine_pops"],8193)
        self.assertEqual(groups["second chance"]["suffix_stages"], [0,1,0,0])
        self.assertEqual(groups["second chance"]["coverage"]["fixed_in_live_bands"]["windows"],0)
        for damaged in (log[:-1], log + log[-2:], [log[0].replace("8193 0", "8192 0"), *log[1:]]):
            with self.assertRaises(ValueError):
                list(checked_windows(damaged, refs))
