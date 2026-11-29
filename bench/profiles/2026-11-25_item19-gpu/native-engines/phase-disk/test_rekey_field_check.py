# SPDX-License-Identifier: AGPL-3.0-or-later
import math
import unittest
from rekey_field_check import PARAMS, QUERY, REPLY, verify


class RekeyFieldCheck(unittest.TestCase):
    def test_goal_settled_exhausted_and_fallback(self):
        # Exact slack 1 in this fixture isolates the generation and source-box branches.
        for goal, tag, exhausted, fine, expected in [
            (8, 0, 0, 0, 2.), (0, 12, 1, 0, 6.), (0, 0, 1, 0, math.inf),
            (0, 0, 0, 0, 9.), (8, 12, 0, 1, 8.), (8, 0, 0, 1, 11.), (8, 0, 1, 1, math.inf)
        ]:
            params = PARAMS.pack(*(0,0,2,2), *(0,0,2,2), *(0,0,0,0), *(0,0,0,0),
                                 1,0,8,8,exhausted,exhausted,fine,11.,12.,1.,0.)
            q = QUERY.pack(1,1,0,3.,2.,goal,*((6.,tag)*4),8.,tag)
            self.assertEqual(verify(params,q,REPLY.pack(expected,3.+expected),3,3),
                             (1,int(math.isfinite(expected))))
            with self.assertRaises(ValueError):
                verify(params,q,REPLY.pack(4.,7.),3,3)
