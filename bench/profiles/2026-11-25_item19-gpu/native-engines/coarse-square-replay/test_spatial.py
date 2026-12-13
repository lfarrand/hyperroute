# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from spatial import grouped


class GroupedTiles(unittest.TestCase):
    def test_queue_does_not_cover_requests_before_submission(self):
        # A0, A1, B0 (issue A and B), A2, C0, B1. C never fills a batch.
        cells = [(0, x, 0) for x in (0, 1, 4, 2, 8, 5)]
        g = grouped(cells, 4, 2)
        self.assertEqual(g['dispatches'], 1)
        self.assertEqual(g['unissued_tail_tiles'], 1)
        self.assertEqual(g['at_least_requests_since_submission'][1], 2)
        self.assertEqual(g['at_least_requests_since_submission'][4], 0)

    def test_layers_do_not_share_results(self):
        g = grouped([(0, 0, 0), (1, 0, 0), (0, 1, 0)], 4, 1)
        self.assertEqual(g['dispatches'], 2)
        self.assertEqual(g['at_least_requests_since_submission'][1], 1)

    def test_empty_build(self):
        g = grouped([], 4, 16)
        self.assertEqual(g['dispatches'], 0)
        self.assertEqual(g['unissued_tail_tiles'], 0)
        self.assertFalse(any(g['at_least_requests_since_submission'].values()))
