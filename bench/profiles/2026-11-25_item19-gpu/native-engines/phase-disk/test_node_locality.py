# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from node_locality import LAYOUTS, address, simulate


class NodeLayout(unittest.TestCase):
    def test_all_nodes_map_uniquely_across_partial_tiles_and_stripes(self):
        for layout in LAYOUTS:
            for w, h, layers in ((1, 1, 2), (11, 7, 4), (13, 9, 3)):
                size = w*h*layers
                indices = [address(n, w, h, layers, layout) for n in range(size)]
                self.assertEqual(len(set(indices)), size)
                self.assertGreaterEqual(min(indices), 0)
        self.assertEqual(address(30, 5, 3, 3, "stripe-1"), 2)
        self.assertEqual(address(2, 5, 3, 3, "layer-major"), 2)

    def test_warm_boundary_hits_and_lru_eviction_in_the_same_set(self):
        # 0 and 2 share a set; touching 0 keeps it when 4 arrives.
        self.assertEqual(simulate([0, 2, 0, 4, 0, 2, 1, 1], 3, 2, 2), 3)
        self.assertEqual(simulate([0, 1, 0, 1], 2, 1, 2), 0)
