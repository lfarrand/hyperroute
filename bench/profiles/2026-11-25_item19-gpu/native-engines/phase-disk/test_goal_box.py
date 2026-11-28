# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from goal_box_evidence import expand, float_word


class GoalBoxTest(unittest.TestCase):
    # One partial edge tile. Weight is exactly 1 in binary64.
    header = (6, 5, 1, 1, 2, 2, 0, 0x3ff00000, 1, 1)

    def test_formula_and_edge_padding(self):
        values, modes, changed = expand(self.header + (0, 0))
        self.assertEqual((modes, changed), ([1,0,0,0], 0))
        self.assertEqual(values[0], float_word(2**0.5))
        self.assertEqual(values[9], float_word(0))
        self.assertEqual(values[63], values[4*8+5])

    def test_adaptive_planes(self):
        base, _, _ = expand(self.header + (0, 0))
        header = (*self.header[:9], 4, 1, 0)
        # Four descriptors end at word 16. Exercise both halves of the mask.
        wire = header + (0, (1<<30)|16, (2<<30)|17, (3<<30)|21, 9, 1, 1<<31, 7, 11, *range(64))
        values, modes, changed = expand(wire)
        self.assertEqual(modes, [1,1,1,1])
        self.assertEqual(values, (*base, *(9,)*64, 7, *base[1:63], 11, *range(64)))
        self.assertEqual(changed, sum(v!=b for v,b in zip(values,base*4)))

    def test_bad_directory_and_trailing_data(self):
        for packet in (self.header+(1,0,1), self.header+(0,0,7), self.header+(0,1)):
            with self.assertRaises(ValueError):
                expand(packet)
