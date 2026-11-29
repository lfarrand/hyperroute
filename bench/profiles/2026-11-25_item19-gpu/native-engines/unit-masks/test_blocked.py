# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from blocked import blocked


class TestBlocked(unittest.TestCase):
    def test_terminal_and_occupancy_exceptions(self):
        row = [0] * 54
        row[3] = 1 << 9
        row[6+9] = 0x10000000
        self.assertTrue(blocked(row, False))
        row[4] = row[3]
        self.assertFalse(blocked(row, True))
        row[22+9] = 1
        self.assertTrue(blocked(row, True))
        self.assertFalse(blocked(row, False))

    def test_inactive_cells_and_ownership_only(self):
        row = [0] * 54
        self.assertTrue(blocked(row, False))
        row[3] = 1
        row[6] = 42
        self.assertFalse(blocked(row, False))
