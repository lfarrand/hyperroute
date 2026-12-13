# SPDX-License-Identifier: AGPL-3.0-or-later
"""A full filed replay and two corruptions of the observed state and geometry."""
import json
import unittest
from zipfile import ZipFile

from seed_adaptive_crossing_replay import replay
from seed_adaptive_crossing_verify import ARCHIVE, REKEY, RESULT, ROOT, digest, verify


class AdaptiveCrossingTests(unittest.TestCase):
    def test_filed_route(self):
        self.assertEqual(digest(ARCHIVE.read_bytes()),'b93d8bdcb4dfae06b17f141b849488c849b9148b2cd9a8731556cdd71612379f')
        with ZipFile(ARCHIVE) as z:
            self.assertEqual(verify(z.read),json.loads(RESULT.read_bytes()))

    def test_corruptions(self):
        with ZipFile(ARCHIVE) as z, ZipFile(ROOT/REKEY) as fields:
            for member,offset,error in [('labels',12,'checkpoint'),('edges',0,'geometry probe')]:
                with self.subTest(member=member):
                    damaged=bytearray(z.read(member))
                    damaged[offset]^=1
                    def read(name):
                        return bytes(damaged) if name==member else z.read(name)
                    with self.assertRaisesRegex(ValueError,error):
                        replay(read,fields)


if __name__=='__main__':
    unittest.main()
