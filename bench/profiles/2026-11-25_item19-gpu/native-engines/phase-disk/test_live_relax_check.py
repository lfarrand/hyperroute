# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from live_relax_check import count_dispatches


class LiveRelaxCheck(unittest.TestCase):
    def test_masks_and_boundaries(self):
        selected = {1: {"pops": 80000}}
        rows = ["hr_live_indexed 0", "hr_live_relax 1 8193 7 3 0 2 1", "hr_live_relax 1 60127 1 1 1 0 0"]
        out = count_dispatches(rows, selected)[1]
        self.assertEqual((out["offers"], out["clamped"], out["invalidations"]), (4, 1, 1))
        for bad in ("1 8321 1 1 0 0 0","1 60000 1 2 0 0 1","1 60128 1 1 0 0 0",
                    "1 60000 1 1 0 1 0","1 8193 1 0 0 0 0","2 60000 1 1 0 0 1"):
            with self.assertRaises(ValueError):
                count_dispatches([*rows[:2], "hr_live_relax "+bad], selected)
