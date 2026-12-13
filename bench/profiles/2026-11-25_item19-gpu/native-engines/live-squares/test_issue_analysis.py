# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from issue_analysis import issue_mix


class TestIssueMix(unittest.TestCase):
    def test_oldest_and_newest_tiles_include_trigger_in_past_work(self):
        # Sixteen plus one narrow tiles, and two later requests in the outer tiles.
        cells = [(0,x,0) for x in range(0,68,4)] + [(0,1,0),(0,65,0)]
        batches = [dict(at=17, squares=64)]
        oldest = issue_mix(cells, (0,0,65,0), batches)[0]
        newest = issue_mix(cells, (0,0,65,0), batches, lifo=True)[0]
        self.assertEqual(oldest, dict(at=17, already_requested=16, future=1, never_requested=47))
        self.assertEqual(newest, dict(at=17, already_requested=16, future=1, never_requested=45))

    def test_unavailable_and_mismatched_submissions(self):
        cells = [(0,x,0) for x in range(0,64,4)]
        for at, squares in ((15,64),(16,63),(17,64)):
            with self.assertRaises(ValueError):
                issue_mix(cells, (0,0,63,0), [dict(at=at,squares=squares)])
