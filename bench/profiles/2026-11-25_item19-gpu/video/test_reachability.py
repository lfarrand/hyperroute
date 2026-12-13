# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

import numpy as np

from reachability import flood


class ReachabilityTest(unittest.TestCase):
    def test_source_exception_and_relaxed_edges(self):
        sites = np.zeros((2,4), dtype="<u4")
        sites[0,2] = 512
        sites[1,2] = 256
        sites[1,0] = 0x7f800000
        self.assertFalse(flood(sites, 2, 1, 1, 0, False, True)[0])
        self.assertEqual(flood(sites, 2, 1, 1, 0, False, False)[:2], (True, [1,1]))
        self.assertFalse(flood(sites, 2, 1, 1, 1, False, False)[0])

    def test_vias_require_a_finite_origin_via_and_cannot_wrap_rows(self):
        sites = np.zeros((8,4), dtype="<u4")
        sites[1,2] = 512 | 1
        sites[2,2] = 256
        self.assertFalse(flood(sites, 2, 2, 2, 0, False, True)[0])
        sites[5,2] = 256
        self.assertTrue(flood(sites, 2, 2, 2, 0, True, True)[0])
        sites[1,1] = 0x7f800000
        self.assertFalse(flood(sites, 2, 2, 2, 0, True, True)[0])
