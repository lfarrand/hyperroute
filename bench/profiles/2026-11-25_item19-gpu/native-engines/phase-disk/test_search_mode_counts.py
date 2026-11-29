# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from search_mode_counts import count_modes


class ModeSelectionTest(unittest.TestCase):
    def test_specializations_and_fallback(self):
        windows, lines = [], []
        for mode, (disk, neck, hard, penalised, count_dom, corr, forbid) in (
                (1, (1,0,0,0,0,1,0)), (2, (1,0,0,1,0,0,1)), (0, (1,0,1,0,0,1,0)),
                (0, (9,0,0,0,0,1,0)), (0, (1,1,0,0,0,1,0)), (0, (1,0,0,0,1,1,0))):
            fields = [4, disk, neck, hard, penalised, count_dom, corr, forbid, 0, 8,0,0,0,0,0,0,0]
            stream = "hr_live_indexed 2 0 0 9 9 8 " + "ab"*32
            lines.extend([f"hr_search_mode {mode}", "hr_window_mode\tphase\t" + " ".join(map(str, fields)), stream])
            windows.append(stream)
        self.assertEqual(count_modes(lines, windows), {"phase": {"0": 32, "1": 8, "2": 8}})
        with self.assertRaisesRegex(ValueError, "extra"):
            count_modes(lines, windows[:-1])
        lines[0] = "hr_search_mode 0"
        with self.assertRaisesRegex(ValueError, "specialization"):
            count_modes(lines, windows)
